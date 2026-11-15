// yr_gltf: glTF 가져오기 도구(spec-07b K6b). glTF·glb 하나 → 메시(.yrmesh)·머티리얼 속성 표(.yrmat)·모델(.yrmodel)·텍스처(KTX2) + yr_pack 목록 줄.
// 형식은 src/core/yr_mesh_format.h·yr_material_format.h·yr_model_format.h, 파이프라인 기술 문법은 src/scene/lit.yrpipe 머리 주석.
//
//   yr_gltf <in.gltf|in.glb> -o <폴더> --path <가상 경로 머리> [옵션]
//     --bundle <묶음>        목록 줄의 묶음 이름(기본 model).
//     --depfile <out.d>      읽은 파일(glTF·버퍼·이미지·기술)을 적은 depfile(대상은 목록 파일).
//     --pipeline <a.yrpipe>  여럿 가능. 정점 꼴은 모두 같아야 하고(아니면 실패), 머티리얼 키·텍스처는 합집합. 없으면 빌트인 lit.
//     --no-model             모델을 내지 않습니다. 메시마다 칸 → 머티리얼 경로 목록(meshes/<메시>.slots)을 냅니다.
//     --flatten              (--no-model 과 함께) 장면의 노드 변환을 정점에 구워 메시 하나(<이름>)로 합칩니다. 부분 = (노드, primitive).
//     --cpu-copy             메시에 CPU 사본(위치 f32×3 + u32 인덱스)을 담습니다.
//     --cpu-only             CPU 사본만 담습니다(GPU 판 없음, 가리개 전용 등).
//     --index32              인덱스를 늘 4 바이트로(기본은 정점 65536 개 미만이면 2 바이트).
//     --scale <배율>         위치·이동에 곱합니다(기본 1, glTF 1 단위 = 1 m).
//     --optimize             meshoptimizer 순서 최적화(정점 캐시·과다 그리기·정점 가져오기). 쓰지 않는 정점은 빠집니다.
//     --lod <단계 수>        meshoptimizer 단순화로 LOD 단계를 만듭니다(기본 1 = 원본만).
//     --lod-ratio <비율>     단계마다 인덱스 목표 비율(기본 0.5, 단계 k 의 목표 = 원본 × 비율^k).
//     --lod-error <상한>     단순화 오차 상한(메시 지역 단위, 기본 0.01).
//     --ktx <ktx 도구>       텍스처 굽기 도구(기본: 저장소 build/tools/ktx/bin/ktx).
//
// 산출(-o 폴더 안): <이름>.yrmodel, meshes/<메시>.yrmesh, materials/<머티리얼>.yrmat, textures/<텍스처>.ktx2, <이름>.yrpack.lst.
//   <이름> 은 입력 파일 이름(확장자 뺌). 산출 이름은 <glTF 번호>_<이름> 을 ASCII 소문자로 접은 것입니다(이름이 없으면 번호만).
//   가상 경로: 모델 <path>, 메시 <path>/meshes/<메시>, 머티리얼 <path>/materials/<머티리얼>, 텍스처 <path>/textures/<이미지>_<srgb|linear>.
//   목록 파일 줄은 yr_pack 목록 문법(파일 경로는 목록 파일의 폴더 기준)입니다. 텍스처는 KTX2 안에서 zstd 로 압축되므로 코덱 none.
//
// 좌표: glTF(오른손, 반시계 앞면) → 엔진(왼손, 시계 앞면)은 Z 뒤집기입니다(spec-07b Q5). 위치·법선·접선 z → −z, 접선 w → −w, 이동 z → −z,
// 쿼터니언 (x, y, z, w) → (−x, −y, z, w). 거울 변환은 화면에서 본 감김을 바꾸지 않으므로(glTF 앞면 = 반시계) 삼각형마다 두 꼭짓점을
// 맞바꿔 엔진 앞면(시계)으로 만듭니다. 구운 메시에서는 cross(p1 − p0, p2 − p0) 가 바깥 법선 쪽입니다(엔진 손으로 지은 메시와 같음).
// 모델의 노드에 음수 배율(행렬식 < 0)이 있으면 그 노드의 메시는 런타임에서 뒤집혀 보입니다(Lit 은 앞면을 바꾸지 않음) — 평탄화(--flatten)는
// glTF 규약대로 그 부분의 감김을 한 번 더 바꿔 맞춥니다.
// 정점 꼴은 기술의 vertex 줄입니다. 원본에 없는 법선은 면 법선, 없는 접선은 MikkTSpace(법선 텍스처의 uv, uv 가 없으면 0), 없는 색은 흰색,
// 그 밖은 0 으로 채웁니다. 정규화 정수 칸은 meshoptimizer 양자화로 채우고, 부호 없는 정규화 칸에 [0, 1] 밖 값이 있으면 그 메시의 그 칸만
// F32 로 남기고 알립니다. 삼각형 목록만 받습니다(strip·fan 은 목록으로 풀고, 점·선은 실패).
// 머티리얼은 glTF JSON 을 그대로 걸어 속성 표로 옮깁니다(키 규칙은 yr_material_format.h). 기술에 없는 키의 텍스처는 굽지 않습니다.
//
// 같은 입력이면 같은 출력입니다(시각·절대 경로가 산출에 들어가지 않음). 실패하면 목록 파일을 지우고 1 로 끝납니다.

#define CGLTF_IMPLEMENTATION
#include <cgltf/cgltf.h>
#include <meshoptimizer/meshoptimizer.h>
#include <mikktspace/mikktspace.h>

#include "yr_array.h"
#include "yr_algorithm.h"
#include "yr_map.h"
#include "yr_material_format.h"
#include "yr_mesh_format.h"
#include "yr_model_format.h"
#include "yr_string.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

namespace fs = std::filesystem;

namespace yrgl {

    using namespace yr;

    // VertexType·MeshPositionFormat(yr_gfx_resource.h)의 값. 도구는 gfx 헤더를 넣지 않으므로 값만 둡니다(yr_mesh_asset.cpp 가 대조).
    enum : uint32_t { VT_F32 = 0, VT_I8 = 1, VT_I16 = 2, VT_I32 = 3, VT_U8 = 4, VT_U16 = 5, VT_U32 = 6 };
    constexpr uint32_t POSITION_FLOAT3 = 0;

    struct Args {
        yr::String input, outDir, path, bundle = "model", depfile, ktx;
        yr::Array<yr::String> pipelines;
        bool noModel = false, flatten = false, cpuCopy = false, cpuOnly = false, index32 = false, optimize = false;
        float scale = 1.0f;
        uint32_t lods = 1;
        float lodRatio = 0.5f, lodError = 0.01f;
    };

    int usage() {
        std::fprintf(stderr,
            "usage: yr_gltf <in.gltf|in.glb> -o <dir> --path <virtual path> [--bundle <name>] [--depfile <out.d>]\n"
            "       [--pipeline <a.yrpipe>]... [--no-model [--flatten]] [--cpu-copy | --cpu-only] [--index32] [--scale <f>]\n"
            "       [--optimize] [--lod <n> [--lod-ratio <r>] [--lod-error <e>]] [--ktx <ktx tool>]\n");
        return 1;
    }

    bool parseArgs(int argc, char** argv, Args* a) {
        for(int i = 1; i < argc; ++i) {
            const yr::String s = argv[i];
            auto next = [&](yr::String* v) {
                if(i + 1 >= argc) { std::fprintf(stderr, "yr_gltf: %s 뒤에 값이 없습니다\n", s.cStr()); return false; }
                *v = argv[++i];
                return true;
            };
            yr::String v;
            if(s == "-o") { if(!next(&a->outDir)) return false; }
            else if(s == "--path") { if(!next(&a->path)) return false; }
            else if(s == "--bundle") { if(!next(&a->bundle)) return false; }
            else if(s == "--depfile") { if(!next(&a->depfile)) return false; }
            else if(s == "--ktx") { if(!next(&a->ktx)) return false; }
            else if(s == "--pipeline") { if(!next(&v)) return false; a->pipelines.pushBack(std::move(v)); }
            else if(s == "--no-model") { a->noModel = true; }
            else if(s == "--flatten") { a->flatten = true; }
            else if(s == "--cpu-copy") { a->cpuCopy = true; }
            else if(s == "--cpu-only") { a->cpuOnly = true; }
            else if(s == "--index32") { a->index32 = true; }
            else if(s == "--optimize") { a->optimize = true; }
            else if(s == "--scale") {
                if(!next(&v)) return false;
                char* e = nullptr; a->scale = std::strtof(v.cStr(), &e);
                if(!e || *e || !std::isfinite(a->scale) || a->scale <= 0.0f) { std::fprintf(stderr, "yr_gltf: --scale 는 양수입니다: %s\n", v.cStr()); return false; }
            }
            else if(s == "--lod") {
                if(!next(&v)) return false;
                char* e = nullptr; const unsigned long n = std::strtoul(v.cStr(), &e, 10);
                if(!e || *e || n < 1 || n > 16) { std::fprintf(stderr, "yr_gltf: --lod 는 1~16 입니다: %s\n", v.cStr()); return false; }
                a->lods = uint32_t(n);
            }
            else if(s == "--lod-ratio") {
                if(!next(&v)) return false;
                char* e = nullptr; a->lodRatio = std::strtof(v.cStr(), &e);
                if(!e || *e || !(a->lodRatio > 0.0f && a->lodRatio < 1.0f)) { std::fprintf(stderr, "yr_gltf: --lod-ratio 는 (0, 1) 입니다: %s\n", v.cStr()); return false; }
            }
            else if(s == "--lod-error") {
                if(!next(&v)) return false;
                char* e = nullptr; a->lodError = std::strtof(v.cStr(), &e);
                if(!e || *e || !std::isfinite(a->lodError) || a->lodError < 0.0f) { std::fprintf(stderr, "yr_gltf: --lod-error 는 0 이상입니다: %s\n", v.cStr()); return false; }
            }
            else if(!s.empty() && s[0] == '-') { std::fprintf(stderr, "yr_gltf: 모르는 옵션 %s\n", s.cStr()); return false; }
            else if(a->input.empty()) { a->input = s.clone(); }
            else { std::fprintf(stderr, "yr_gltf: 입력은 하나입니다: %s\n", s.cStr()); return false; }
        }
        if(a->input.empty() || a->outDir.empty() || a->path.empty()) { return false; }
        if(a->flatten && !a->noModel) { std::fprintf(stderr, "yr_gltf: --flatten 은 --no-model 과 함께 씁니다\n"); return false; }
        if(a->cpuCopy && a->cpuOnly) { std::fprintf(stderr, "yr_gltf: --cpu-copy 와 --cpu-only 는 하나만\n"); return false; }
        if(a->path.front() == '/' || a->path.back() == '/' || a->path.find('\\') != yr::String::NPOS || a->path.find(' ') != yr::String::NPOS) {
            std::fprintf(stderr, "yr_gltf: --path 는 앞뒤 '/'·'\\'·공백이 없어야 합니다: %s\n", a->path.cStr());
            return false;
        }
        if(a->pipelines.empty()) { a->pipelines.pushBack(YRGL_DEFAULT_PIPELINE); }
        if(a->ktx.empty()) { a->ktx = YRGL_DEFAULT_KTX; }
        return true;
    }

    // ---------------------------------------------------------------- 파이프라인 기술
    struct VertexElement {
        uint32_t semantic = 0;
        uint32_t type = VT_F32;
        uint32_t components = 0;
        bool normalized = false;
        bool operator==(const VertexElement& o) const { return semantic == o.semantic && type == o.type && components == o.components && normalized == o.normalized; }
    };
    struct Descriptor {
        yr::String file, name;
        yr::Array<VertexElement> vertex;
        yr::Set<yr::String> values;
        yr::Map<yr::String, bool> textures;   // 키 → sRGB
        yr::Set<yr::String> alpha;
        bool doubleSided = false;
    };

    /// .yrpipe 읽기(문법은 src/scene/lit.yrpipe 머리 주석).
    bool readDescriptor(const yr::String& file, Descriptor* d) {
        std::ifstream in(file.cStr(), std::ios::binary);
        if(!in) { std::fprintf(stderr, "yr_gltf: 기술 파일을 열 수 없습니다: %s\n", file.cStr()); return false; }
        d->file = file.clone();
        static const char* const SEMANTICS[VERTEX_SEMANTIC_COUNT] = { "POSITION", "NORMAL", "TANGENT", "TEXCOORD0", "TEXCOORD1", "COLOR0", "JOINTS0", "WEIGHTS0" };
        std::string line;
        int lineNo = 0;
        bool hasVertex = false;
        while(std::getline(in, line)) {
            ++lineNo;
            if(!line.empty() && line.back() == '\r') { line.pop_back(); }
            size_t b = line.find_first_not_of(" \t");
            if(b == std::string::npos || line[b] == '#') { continue; }
            const size_t eq = line.find('=');
            auto fail = [&](const char* what) { std::fprintf(stderr, "yr_gltf: %s:%d: %s: %s\n", file.cStr(), lineNo, what, line.c_str()); return false; };
            if(eq == std::string::npos) { return fail("'키 = 값' 이 아닙니다"); }
            yr::String key(line.data() + b, eq - b);
            while(!key.empty() && (key.back() == ' ' || key.back() == '\t')) { key.popBack(); }
            yr::Array<yr::String> f;
            { std::istringstream ss(line.substr(eq + 1)); std::string w; while(ss >> w) { f.pushBack(yr::String(w.data(), w.size())); } }
            if(key == "name") { if(f.size() != 1) return fail("name 은 칸 하나"); d->name = std::move(f[0]); }
            else if(key == "vertex") {
                if(f.empty()) return fail("vertex 가 비었습니다");
                for(const yr::String& e : f) {
                    const size_t c = e.find(':'), x = e.rfind('x');
                    if(c == yr::String::NPOS || x == yr::String::NPOS || x < c) return fail("정점 칸은 <의미>:<형식>x<성분 수>");
                    VertexElement v;
                    const yr::String sem = e.substr(0, c), fmt = e.substr(c + 1, x - c - 1), n = e.substr(x + 1);
                    uint32_t s = VERTEX_SEMANTIC_COUNT;
                    for(uint32_t k = 0; k < VERTEX_SEMANTIC_COUNT; ++k) { if(sem == SEMANTICS[k]) { s = k; } }
                    if(s == VERTEX_SEMANTIC_COUNT) return fail("모르는 의미");
                    v.semantic = s;
                    yr::String base = fmt.clone();
                    if(!base.empty() && base.back() == 'N') { v.normalized = true; base.popBack(); }
                    if(base == "F32") { v.type = VT_F32; }
                    else if(base == "I8") { v.type = VT_I8; }
                    else if(base == "I16") { v.type = VT_I16; }
                    else if(base == "I32") { v.type = VT_I32; }
                    else if(base == "U8") { v.type = VT_U8; }
                    else if(base == "U16") { v.type = VT_U16; }
                    else if(base == "U32") { v.type = VT_U32; }
                    else return fail("모르는 형식");
                    if(v.normalized && (v.type == VT_F32 || v.type == VT_I32 || v.type == VT_U32)) return fail("N 은 8·16 비트 정수에만");
                    if(n.size() != 1 || n[0] < '1' || n[0] > '4') return fail("성분 수는 1~4");
                    v.components = uint32_t(n[0] - '0');
                    for(const VertexElement& o : d->vertex) { if(o.semantic == v.semantic) return fail("같은 의미가 둘"); }
                    d->vertex.pushBack(v);
                }
                hasVertex = true;
            }
            else if(key == "value") {
                if(f.size() < 2) return fail("value 는 <키> <타입> <기본값...>");
                const yr::String& t = f[1];
                size_t want = 0;
                if(t == "float" || t == "int" || t == "bool" || t == "string") { want = 1; }
                else if(t == "vec2") { want = 2; }
                else if(t == "vec3") { want = 3; }
                else if(t == "vec4") { want = 4; }
                else return fail("모르는 값 타입");
                if(f.size() != 2 + want) return fail("기본값 개수가 타입과 다릅니다");
                if(!d->values.insert(f[0].clone())) return fail("같은 키가 둘");
            }
            else if(key == "texture") {
                if(f.size() != 3) return fail("texture 는 <키> <srgb|linear> <채널>");
                if(f[1] != "srgb" && f[1] != "linear") return fail("색 공간은 srgb·linear");
                if(f[2].findFirstNotOf("rgba") != yr::String::NPOS) return fail("채널은 r·g·b·a 의 조합");
                if(!d->textures.tryEmplace(f[0].clone(), f[1] == "srgb").second) return fail("같은 텍스처 키가 둘");
            }
            else if(key == "alpha") {
                for(const yr::String& m : f) {
                    if(m != "OPAQUE" && m != "MASK" && m != "BLEND") return fail("알파 꼴은 OPAQUE·MASK·BLEND");
                    d->alpha.insert(m.clone());
                }
            }
            else if(key == "doubleSided") {
                if(f.size() != 1 || (f[0] != "yes" && f[0] != "no")) return fail("doubleSided 는 yes·no");
                d->doubleSided = f[0] == "yes";
            }
            // 데이터 주도 파이프라인의 줄(spec-07b K6d: 패스·세트 2 꼴·컴퓨트 자리)은 런타임(core/yr_pipeline_descriptor)만 읽습니다.
            // 굽기에 쓰는 것(정점 꼴·키·색 공간)이 아니라 건너뜁니다. 그 밖의 모르는 키는 거절합니다.
            else if(key == "pass" || key == "block" || key == "slot" || key == "samplers" || key == "compute") {}
            else return fail("모르는 키");
        }
        if(!hasVertex) { std::fprintf(stderr, "yr_gltf: %s: vertex 줄이 없습니다\n", file.cStr()); return false; }
        if(yr::findIf(d->vertex.begin(), d->vertex.end(), [](const VertexElement& v) { return v.semantic == 0; }) == d->vertex.end()) {
            std::fprintf(stderr, "yr_gltf: %s: vertex 에 POSITION 이 없습니다\n", file.cStr());
            return false;
        }
        return true;
    }

    // ---------------------------------------------------------------- 바이트·글자 칸
    class ByteWriter {
    public:
        yr::Array<uint8_t> bytes;
        void put(const void* p, size_t n) { bytes.insert(bytes.end(), (const uint8_t*)p, (const uint8_t*)p + n); }
        void pad4() { while(bytes.size() % 4) { bytes.pushBack(0); } }
    };
    class StringPool {
    public:
        yr::String chars;
        void add(yr::StringView s, uint32_t* offset, uint32_t* length) { *offset = uint32_t(chars.size()); *length = uint32_t(s.size()); chars += s; }
    };

    /// 경계: 점을 더하고 AABB + 구(AABB 중심, 가장 먼 점까지)를 냅니다. 구는 두 번째 걸음에서 셉니다.
    class BoundsBuilder {
    public:
        float mn[3] = { 0, 0, 0 }, mx[3] = { 0, 0, 0 };
        bool any = false;
        void add(const float* p) {
            if(!any) { for(int k = 0; k < 3; ++k) { mn[k] = mx[k] = p[k]; } any = true; return; }
            for(int k = 0; k < 3; ++k) { mn[k] = yr::min(mn[k], p[k]); mx[k] = yr::max(mx[k], p[k]); }
        }
        /// add 를 다 한 뒤 같은 점들로 반지름을 셉니다.
        void radius(const float* p, float* r2) const {
            float d2 = 0;
            for(int k = 0; k < 3; ++k) { const float c = (mn[k] + mx[k]) * 0.5f; d2 += (p[k] - c) * (p[k] - c); }
            *r2 = yr::max(*r2, d2);
        }
        MeshBounds finish(float r2) const {
            MeshBounds b{};
            for(int k = 0; k < 3; ++k) { b.aabbMin[k] = mn[k]; b.aabbMax[k] = mx[k]; b.center[k] = (mn[k] + mx[k]) * 0.5f; }
            b.radius = std::sqrt(r2);
            return b;
        }
    };

    /// 도구 안의 정점(모든 의미를 float 로).
    struct Vtx {
        float pos[3], nrm[3], tan[4], uv0[2], uv1[2], col[4], jnt[4], wgt[4];
    };

    /// MikkTSpace 가 모서리(면 × 3) 배열을 읽고 쓰는 자리.
    struct MikkCorners {
        yr::Array<Vtx>* corners;
        int uvSet;
    };

    // ---------------------------------------------------------------- 머티리얼 JSON 걷기
    struct TextureRef {
        int image = -1;
        uint32_t texCoord = 0;
        uint32_t magFilter = 0, minFilter = 0, wrapS = MATERIAL_WRAP_REPEAT, wrapT = MATERIAL_WRAP_REPEAT;
        bool transform = false;
        float offset[2] = { 0, 0 }, rotation = 0, scale[2] = { 1, 1 };
        int transformTexCoord = -1;
    };
    struct Property {
        yr::String key;
        uint32_t type = 0;
        float f[4] = { 0, 0, 0, 0 };
        int32_t i = 0;
        yr::String s;
        TextureRef tex;
    };

    /// glTF JSON(jsmn 토큰) 위에서 머티리얼 하나를 속성 목록으로 펼칩니다(키 규칙은 yr_material_format.h).
    class MaterialWalker {
    public:
        const char* js = nullptr;
        const jsmntok_t* tok = nullptr;
        const cgltf_data* data = nullptr;
        yr::Array<Property>* out = nullptr;
        yr::Array<yr::String>* warnings = nullptr;

        /// 토큰 i 의 하위 나무 다음 토큰.
        int skip(int i) const {
            int pending = 1;
            while(pending > 0) { pending += tok[i].size - 1; ++i; }
            return i;
        }
        yr::String raw(int i) const { return yr::String(js + tok[i].start, size_t(tok[i].end - tok[i].start)); }
        /// JSON 문자열 토큰의 내용(이스케이프 풀기).
        yr::String str(int i) const {
            yr::String r;
            for(ptrdiff_t p = tok[i].start; p < tok[i].end; ++p) {
                const char c = js[p];
                if(c != '\\' || p + 1 >= tok[i].end) { r += c; continue; }
                const char e = js[++p];
                if(e == 'n') { r += '\n'; }
                else if(e == 't') { r += '\t'; }
                else if(e == 'r') { r += '\r'; }
                else if(e == 'b') { r += '\b'; }
                else if(e == 'f') { r += '\f'; }
                else if(e == 'u' && p + 4 < tok[i].end) {
                    unsigned cp = unsigned(std::strtoul(yr::String(js + p + 1, 4).cStr(), nullptr, 16));
                    p += 4;
                    if(cp >= 0xD800 && cp < 0xDC00 && p + 6 < tok[i].end && js[p + 1] == '\\' && js[p + 2] == 'u') {
                        const unsigned lo = unsigned(std::strtoul(yr::String(js + p + 3, 4).cStr(), nullptr, 16));
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        p += 6;
                    }
                    if(cp < 0x80) { r += char(cp); }
                    else if(cp < 0x800) { r += char(0xC0 | (cp >> 6)); r += char(0x80 | (cp & 0x3F)); }
                    else if(cp < 0x10000) { r += char(0xE0 | (cp >> 12)); r += char(0x80 | ((cp >> 6) & 0x3F)); r += char(0x80 | (cp & 0x3F)); }
                    else { r += char(0xF0 | (cp >> 18)); r += char(0x80 | ((cp >> 12) & 0x3F)); r += char(0x80 | ((cp >> 6) & 0x3F)); r += char(0x80 | (cp & 0x3F)); }
                }
                else { r += e; }
            }
            return r;
        }
        bool isNumber(int i) const {
            if(tok[i].type != JSMN_PRIMITIVE) { return false; }
            const char c = js[tok[i].start];
            return c == '-' || (c >= '0' && c <= '9');
        }
        float num(int i) const { return std::strtof(raw(i).cStr(), nullptr); }
        /// 객체 i 의 키 name 의 값 토큰(없으면 -1).
        int find(int i, const char* name) const {
            if(tok[i].type != JSMN_OBJECT) { return -1; }
            int k = i + 1;
            for(int n = 0; n < tok[i].size; ++n) {
                if(str(k) == name) { return k + 1; }
                k = skip(k + 1);
            }
            return -1;
        }

        /// 객체 i 를 prefix 아래로 펼칩니다.
        void walk(int i, const yr::String& prefix) {
            int k = i + 1;
            for(int n = 0; n < tok[i].size; ++n) {
                const yr::String name = str(k);
                const int v = k + 1;
                k = skip(v);
                if(name == "pbrMetallicRoughness" && prefix.empty() && tok[v].type == JSMN_OBJECT) { walk(v, prefix); }
                else if(name == "extensions" && tok[v].type == JSMN_OBJECT) {
                    int e = v + 1;
                    for(int m = 0; m < tok[v].size; ++m) {
                        const yr::String ext = str(e);
                        if(tok[e + 1].type == JSMN_OBJECT) { walk(e + 1, prefix + ext + "."); }
                        e = skip(e + 1);
                    }
                }
                else if(name == "extras") { Property p; p.key = prefix + "extras"; p.type = uint32_t(MaterialValueType::STRING); p.s = raw(v); out->pushBack(std::move(p)); }
                else if(tok[v].type == JSMN_OBJECT && find(v, "index") >= 0 && isNumber(find(v, "index"))) { textureInfo(v, prefix + name); }
                else if(tok[v].type == JSMN_OBJECT) { walk(v, prefix + name + "."); }
                else { value(v, prefix + name); }
            }
        }

        /// 숫자·불·문자열·숫자 배열(1~4) 하나.
        void value(int v, const yr::String& key) {
            Property p;
            p.key = key.clone();
            if(tok[v].type == JSMN_STRING) { p.type = uint32_t(MaterialValueType::STRING); p.s = str(v); out->pushBack(std::move(p)); return; }
            if(tok[v].type == JSMN_PRIMITIVE) {
                const char c = js[tok[v].start];
                if(c == 't' || c == 'f') { p.type = uint32_t(MaterialValueType::BOOL); p.i = c == 't' ? 1 : 0; out->pushBack(std::move(p)); return; }
                if(c == 'n') { return; }
                p.type = uint32_t(MaterialValueType::FLOAT); p.f[0] = num(v); out->pushBack(std::move(p)); return;
            }
            if(tok[v].type == JSMN_ARRAY && tok[v].size >= 1 && tok[v].size <= 4) {
                bool numbers = true;
                for(int m = 0; m < tok[v].size; ++m) { numbers = numbers && isNumber(v + 1 + m); }
                if(numbers) {
                    for(int m = 0; m < tok[v].size; ++m) { p.f[m] = num(v + 1 + m); }
                    p.type = uint32_t(MaterialValueType::FLOAT) + uint32_t(tok[v].size - 1);
                    out->pushBack(std::move(p));
                    return;
                }
            }
            warnings->pushBack("담지 않은 값(숫자 1~4 개 배열이 아님): " + key);
        }

        /// 텍스처 정보 객체(index·texCoord·KHR_texture_transform + 그 밖 값은 <키>.<이름>).
        void textureInfo(int v, const yr::String& key) {
            Property p;
            p.key = key.clone();
            p.type = uint32_t(MaterialValueType::TEXTURE);
            const int index = int(num(find(v, "index")));
            if(index < 0 || size_t(index) >= data->textures_count) { warnings->pushBack("텍스처 번호가 범위 밖: " + key); return; }
            const cgltf_texture& t = data->textures[index];
            const cgltf_image* img = t.image ? t.image : (t.has_basisu ? t.basisu_image : (t.has_webp ? t.webp_image : nullptr));
            p.tex.image = img ? int(img - data->images) : -1;
            if(t.sampler) {
                p.tex.magFilter = uint32_t(t.sampler->mag_filter);
                p.tex.minFilter = uint32_t(t.sampler->min_filter);
                p.tex.wrapS = uint32_t(t.sampler->wrap_s);
                p.tex.wrapT = uint32_t(t.sampler->wrap_t);
            }
            int k = v + 1;
            for(int n = 0; n < tok[v].size; ++n) {
                const yr::String name = str(k);
                const int w = k + 1;
                k = skip(w);
                if(name == "index") { continue; }
                if(name == "texCoord" && isNumber(w)) { p.tex.texCoord = uint32_t(num(w)); continue; }
                if(name == "extensions" && tok[w].type == JSMN_OBJECT) {
                    int e = w + 1;
                    for(int m = 0; m < tok[w].size; ++m) {
                        const yr::String ext = str(e);
                        const int o = e + 1;
                        if(ext == "KHR_texture_transform" && tok[o].type == JSMN_OBJECT) {
                            p.tex.transform = true;
                            const int off = find(o, "offset"), rot = find(o, "rotation"), sc = find(o, "scale"), tc = find(o, "texCoord");
                            if(off >= 0 && tok[off].type == JSMN_ARRAY && tok[off].size == 2) { p.tex.offset[0] = num(off + 1); p.tex.offset[1] = num(off + 2); }
                            if(rot >= 0 && isNumber(rot)) { p.tex.rotation = num(rot); }
                            if(sc >= 0 && tok[sc].type == JSMN_ARRAY && tok[sc].size == 2) { p.tex.scale[0] = num(sc + 1); p.tex.scale[1] = num(sc + 2); }
                            if(tc >= 0 && isNumber(tc)) { p.tex.transformTexCoord = int(num(tc)); }
                        }
                        else if(tok[o].type == JSMN_OBJECT) { walk(o, key + "." + ext + "."); }
                        e = skip(o);
                    }
                    continue;
                }
                if(name == "extras") { Property x; x.key = key + ".extras"; x.type = uint32_t(MaterialValueType::STRING); x.s = raw(w); out->pushBack(std::move(x)); continue; }
                if(tok[w].type == JSMN_OBJECT) { walk(w, key + "." + name + "."); continue; }
                value(w, key + "." + name);
            }
            out->pushBack(std::move(p));
        }
    };

    /// 이름 → 산출 이름(<번호>_<ASCII 소문자 접기>).
    yr::String outName(size_t index, const char* name) {
        yr::String r = yr::String::number(index);
        if(!name || !*name) { return r; }
        yr::String s;
        for(const char* c = name; *c && s.size() < 48; ++c) {
            char ch = *c;
            if(ch >= 'A' && ch <= 'Z') { ch = char(ch - 'A' + 'a'); }
            const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-' || ch == '.';
            s += ok ? ch : '_';
        }
        return r + "_" + s;
    }

    bool writeFile(const fs::path& p, const void* data, size_t size) {
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
        std::ofstream o(p, std::ios::binary | std::ios::trunc);
        if(!o) { std::fprintf(stderr, "yr_gltf: 쓸 수 없습니다: %s\n", p.u8string().c_str()); return false; }
        o.write((const char*)data, std::streamsize(size));
        return bool(o);
    }

    /// glTF 의 열·행렬(열 우선 16) → 이동·회전(쿼터니언)·크기. glTF 는 기울임 없는 TRS 만 허용합니다.
    void decompose(const float* m, float* t, float* q, float* s) {
        t[0] = m[12]; t[1] = m[13]; t[2] = m[14];
        float c[3][3];
        for(int j = 0; j < 3; ++j) {
            s[j] = std::sqrt(m[j * 4 + 0] * m[j * 4 + 0] + m[j * 4 + 1] * m[j * 4 + 1] + m[j * 4 + 2] * m[j * 4 + 2]);
        }
        const float det = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[4] * (m[1] * m[10] - m[2] * m[9]) + m[8] * (m[1] * m[6] - m[2] * m[5]);
        if(det < 0) { s[0] = -s[0]; }
        for(int j = 0; j < 3; ++j) { for(int r = 0; r < 3; ++r) { c[j][r] = s[j] != 0 ? m[j * 4 + r] / s[j] : (r == j ? 1.0f : 0.0f); } }
        // 열 c[j] 가 회전 행렬의 열. R(r, j) = c[j][r].
        const float tr = c[0][0] + c[1][1] + c[2][2];
        if(tr > 0) {
            const float k = std::sqrt(tr + 1.0f) * 2.0f;
            q[3] = 0.25f * k; q[0] = (c[1][2] - c[2][1]) / k; q[1] = (c[2][0] - c[0][2]) / k; q[2] = (c[0][1] - c[1][0]) / k;
        }
        else if(c[0][0] > c[1][1] && c[0][0] > c[2][2]) {
            const float k = std::sqrt(1.0f + c[0][0] - c[1][1] - c[2][2]) * 2.0f;
            q[3] = (c[1][2] - c[2][1]) / k; q[0] = 0.25f * k; q[1] = (c[1][0] + c[0][1]) / k; q[2] = (c[2][0] + c[0][2]) / k;
        }
        else if(c[1][1] > c[2][2]) {
            const float k = std::sqrt(1.0f + c[1][1] - c[0][0] - c[2][2]) * 2.0f;
            q[3] = (c[2][0] - c[0][2]) / k; q[0] = (c[1][0] + c[0][1]) / k; q[1] = 0.25f * k; q[2] = (c[2][1] + c[1][2]) / k;
        }
        else {
            const float k = std::sqrt(1.0f + c[2][2] - c[0][0] - c[1][1]) * 2.0f;
            q[3] = (c[0][1] - c[1][0]) / k; q[0] = (c[2][0] + c[0][2]) / k; q[1] = (c[2][1] + c[1][2]) / k; q[2] = 0.25f * k;
        }
    }

    /// 산출 메시 하나가 담을 primitive 하나(+ 평탄화면 그 노드의 세계 행렬).
    struct Instance {
        const cgltf_primitive* prim = nullptr;
        bool hasMatrix = false;
        float matrix[16];
    };
    struct OutMesh {
        yr::String name;
        yr::Array<Instance> instances;
    };

    bool bake(const Args& args, yr::Array<yr::String>* deps, yr::String* listText) {
        // ---- 기술
        yr::Array<Descriptor> descs(args.pipelines.size());
        for(size_t i = 0; i < args.pipelines.size(); ++i) {
            if(!readDescriptor(args.pipelines[i], &descs[i])) { return false; }
            deps->pushBack(args.pipelines[i].clone());
            if(!(descs[i].vertex == descs[0].vertex)) {
                std::fprintf(stderr, "yr_gltf: 기술의 정점 꼴이 다릅니다: %s 와 %s\n", args.pipelines[0].cStr(), args.pipelines[i].cStr());
                return false;
            }
        }
        yr::Map<yr::String, bool> textureKeys;
        yr::Set<yr::String> valueKeys, alphaModes;
        bool doubleSided = false;
        for(const Descriptor& d : descs) {
            for(const auto& t : d.textures) {
                const auto r = textureKeys.tryEmplace(t.first.clone(), t.second);
                if(!r.second && *r.first != t.second) { std::fprintf(stderr, "yr_gltf: 텍스처 %s 의 색 공간이 기술끼리 다릅니다\n", t.first.cStr()); return false; }
            }
            for(const yr::String& v : d.values) { valueKeys.insert(v.clone()); }
            for(const yr::String& m : d.alpha) { alphaModes.insert(m.clone()); }
            doubleSided = doubleSided || d.doubleSided;
        }
        const yr::Array<VertexElement>& profile = descs[0].vertex;
        bool needNormal = false, needTangent = false;
        for(const VertexElement& v : profile) {
            if(v.semantic == uint32_t(VertexSemantic::NORMAL)) { needNormal = true; }
            if(v.semantic == uint32_t(VertexSemantic::TANGENT)) { needTangent = true; needNormal = true; }
            if(v.semantic == uint32_t(VertexSemantic::POSITION) && !(v.type == VT_F32 && v.components == 3)) {
                std::fprintf(stderr, "yr_gltf: POSITION 은 F32x3 만 받습니다(%s)\n", descs[0].file.cStr());
                return false;
            }
        }

        // ---- glTF
        cgltf_options options{};
        cgltf_data* data = nullptr;
        if(cgltf_parse_file(&options, args.input.cStr(), &data) != cgltf_result_success) {
            std::fprintf(stderr, "yr_gltf: glTF 를 읽을 수 없습니다: %s\n", args.input.cStr());
            return false;
        }
        struct Free { cgltf_data* d; ~Free() { cgltf_free(d); } } freeData{ data };
        if(cgltf_load_buffers(&options, data, args.input.cStr()) != cgltf_result_success) {
            std::fprintf(stderr, "yr_gltf: 버퍼를 읽을 수 없습니다: %s\n", args.input.cStr());
            return false;
        }
        if(cgltf_validate(data) != cgltf_result_success) {
            std::fprintf(stderr, "yr_gltf: glTF 검사 실패: %s\n", args.input.cStr());
            return false;
        }
        for(size_t i = 0; i < data->extensions_required_count; ++i) {
            const yr::String e = data->extensions_required[i];
            if(e != "KHR_texture_transform" && e != "KHR_materials_emissive_strength" && e != "KHR_mesh_quantization") {
                std::fprintf(stderr, "yr_gltf: 받지 않는 필수 확장: %s\n", e.cStr());
                return false;
            }
        }
        const fs::path inputPath = fs::u8path(args.input.cStr());
        const fs::path baseDir = inputPath.parent_path();
        deps->pushBack(args.input.clone());
        for(size_t i = 0; i < data->buffers_count; ++i) {
            const char* uri = data->buffers[i].uri;
            if(uri && std::strncmp(uri, "data:", 5) != 0) {
                yr::String u = uri; cgltf_decode_uri(&u[0]); u.resize(std::strlen(u.cStr()));
                deps->pushBack((baseDir / fs::u8path(u.cStr())).u8string().c_str());
            }
        }
        yr::String stem = inputPath.stem().u8string().c_str();
        for(char& c : stem) { if(c >= 'A' && c <= 'Z') { c = char(c - 'A' + 'a'); } if(c == ' ') { c = '_'; } }
        const fs::path outDir = fs::u8path(args.outDir.cStr());
        yr::Array<yr::String> warnings;
        std::ostringstream list;
        list << "# yr_gltf " << inputPath.filename().u8string() << " (손으로 고치지 마십시오)\n";

        // ---- 머티리얼: JSON 을 걸어 속성 표로
        yr::Array<jsmntok_t> tokens;
        {
            jsmn_parser parser; jsmn_init(&parser);
            const int count = jsmn_parse(&parser, data->json, data->json_size, nullptr, 0);
            if(count <= 0) { std::fprintf(stderr, "yr_gltf: JSON 토큰을 셀 수 없습니다\n"); return false; }
            tokens.resize(size_t(count));
            jsmn_init(&parser);
            if(jsmn_parse(&parser, data->json, data->json_size, tokens.data(), tokens.size()) != count) { std::fprintf(stderr, "yr_gltf: JSON 읽기 실패\n"); return false; }
        }
        MaterialWalker walker;
        walker.js = data->json; walker.tok = tokens.data(); walker.data = data; walker.warnings = &warnings;
        const int materialsTok = walker.find(0, "materials");
        yr::Array<yr::String> materialPaths(data->materials_count);
        yr::Map<yr::Pair<int, bool>, yr::String> texturePaths;   // (이미지, sRGB) → 가상 경로
        bool needDefaultMaterial = false;
        for(size_t mi = 0; mi < data->meshes_count; ++mi) {
            for(size_t pi = 0; pi < data->meshes[mi].primitives_count; ++pi) { if(!data->meshes[mi].primitives[pi].material) { needDefaultMaterial = true; } }
        }
        yr::Array<yr::Array<Property>> materialProps(data->materials_count);
        if(materialsTok >= 0) {
            if(tokens[size_t(materialsTok)].type != JSMN_ARRAY || size_t(tokens[size_t(materialsTok)].size) != data->materials_count) {
                std::fprintf(stderr, "yr_gltf: materials 배열이 cgltf 와 다릅니다\n"); return false;
            }
            int k = materialsTok + 1;
            for(size_t i = 0; i < data->materials_count; ++i) {
                walker.out = &materialProps[i];
                if(tokens[size_t(k)].type == JSMN_OBJECT) { walker.walk(k, ""); }
                k = walker.skip(k);
            }
        }
        for(size_t i = 0; i < data->materials_count; ++i) {
            const yr::String name = outName(i, data->materials[i].name);
            materialPaths[i] = args.path + "/materials/" + name;
            yr::Array<Property>& props = materialProps[i];
            yr::sort(props.begin(), props.end(), [](const Property& a, const Property& b) { return a.key < b.key; });
            for(size_t j = 1; j < props.size(); ++j) {
                if(props[j].key == props[j - 1].key) { std::fprintf(stderr, "yr_gltf: 머티리얼 %s 에 같은 키가 둘: %s\n", name.cStr(), props[j].key.cStr()); return false; }
            }
            for(const Property& p : props) {
                if(p.type == uint32_t(MaterialValueType::TEXTURE)) {
                    const auto t = textureKeys.locate(p.key);
                    if(t != textureKeys.end() && p.tex.image >= 0) { texturePaths.tryEmplace(yr::Pair<int, bool>{ p.tex.image, t->second }); }
                    else if(t == textureKeys.end()) { warnings.pushBack("머티리얼 " + name + ": 기술이 쓰지 않는 텍스처라 굽지 않음: " + p.key); }
                    else { warnings.pushBack("머티리얼 " + name + ": 이미지가 없는 텍스처: " + p.key); }
                }
                else if(p.key == "alphaMode" && !alphaModes.contains(p.s)) { warnings.pushBack("머티리얼 " + name + ": 기술이 받지 않는 알파 꼴 " + p.s); }
                else if(p.key == "doubleSided" && p.i && !doubleSided) { warnings.pushBack("머티리얼 " + name + ": 기술이 양면을 받지 않음"); }
                else if(p.type != uint32_t(MaterialValueType::STRING) && !valueKeys.contains(p.key)) { warnings.pushBack("머티리얼 " + name + ": 기술이 쓰지 않는 값(표에는 담음): " + p.key); }
            }
        }

        // ---- 텍스처 굽기(ktx create)
        const fs::path tmpDir = outDir / ".yr_gltf_tmp";
        for(auto& t : texturePaths) {
            const int ii = t.first.first;
            const bool srgb = t.first.second;
            const cgltf_image& img = data->images[ii];
            const yr::String name = outName(size_t(ii), img.name) + (srgb ? "_srgb" : "_linear");
            t.second = args.path + "/textures/" + name;
            fs::path source;
            yr::Array<uint8_t> bytes;
            yr::String ext = ".png";
            if(img.mime_type && std::strcmp(img.mime_type, "image/jpeg") == 0) { ext = ".jpg"; }
            if(img.uri && std::strncmp(img.uri, "data:", 5) != 0) {
                yr::String u = img.uri; cgltf_decode_uri(&u[0]); u.resize(std::strlen(u.cStr()));
                source = baseDir / fs::u8path(u.cStr());
                deps->pushBack(source.u8string().c_str());
            }
            else if(img.uri) {
                const char* comma = std::strstr(img.uri, ";base64,");
                if(!comma) { std::fprintf(stderr, "yr_gltf: base64 가 아닌 data URI 이미지 %d\n", ii); return false; }
                if(std::strncmp(img.uri, "data:image/jpeg", 15) == 0) { ext = ".jpg"; }
                const char* b64 = comma + 8;
                const size_t len = std::strlen(b64);
                size_t size = len / 4 * 3;
                if(len >= 1 && b64[len - 1] == '=') { --size; }
                if(len >= 2 && b64[len - 2] == '=') { --size; }
                void* decoded = nullptr;
                if(cgltf_load_buffer_base64(&options, size, b64, &decoded) != cgltf_result_success) { std::fprintf(stderr, "yr_gltf: 이미지 %d base64 풀기 실패\n", ii); return false; }
                bytes.assign((const uint8_t*)decoded, size);
                std::free(decoded);
            }
            else if(img.buffer_view && img.buffer_view->buffer->data) {
                const uint8_t* p = (const uint8_t*)img.buffer_view->buffer->data + img.buffer_view->offset;
                bytes.assign(p, img.buffer_view->size);
            }
            else { std::fprintf(stderr, "yr_gltf: 이미지 %d 의 자료가 없습니다\n", ii); return false; }
            if(!bytes.empty()) {
                source = tmpDir / (yr::String::number(ii) + ext).cStr();
                if(!writeFile(source, bytes.data(), bytes.size())) { return false; }
            }
            const fs::path out = outDir / "textures" / (name + ".ktx2").cStr();
            std::error_code ec;
            fs::create_directories(out.parent_path(), ec);
            yr::String cmd = "\"" + args.ktx + "\" create --format " + (srgb ? "R8G8B8A8_SRGB --assign-tf srgb" : "R8G8B8A8_UNORM --assign-tf linear") +
                " --encode uastc --generate-mipmap --zstd 18 \"" + source.u8string().c_str() + "\" \"" + out.u8string().c_str() + "\"";
#ifdef _WIN32
            cmd = "\"" + cmd + "\"";   // cmd /c 가 바깥 따옴표 한 쌍을 벗깁니다.
#endif
            if(std::system(cmd.cStr()) != 0) { std::fprintf(stderr, "yr_gltf: ktx create 실패(이미지 %d): %s\n", ii, source.u8string().c_str()); return false; }
            list << args.bundle.cStr() << " none TEXTURE " << t.second.cStr() << " textures/" << name.cStr() << ".ktx2\n";
        }
        { std::error_code ec; fs::remove_all(tmpDir, ec); }

        // ---- 머티리얼 쓰기
        auto writeMaterial = [&](const yr::Array<Property>& props, const yr::String& name) -> bool {
            ByteWriter w;
            StringPool strings;
            yr::Array<MaterialFileProperty> fileProps;
            yr::Array<MaterialFileTexture> fileTex;
            for(const Property& p : props) {
                MaterialFileProperty fp{};
                strings.add(p.key, &fp.keyOffset, &fp.keyLength);
                fp.type = p.type;
                if(p.type <= uint32_t(MaterialValueType::VEC4)) { std::memcpy(fp.value, p.f, sizeof(fp.value)); }
                else if(p.type == uint32_t(MaterialValueType::INT) || p.type == uint32_t(MaterialValueType::BOOL)) { fp.value[0] = uint32_t(p.i); }
                else if(p.type == uint32_t(MaterialValueType::STRING)) { strings.add(p.s, &fp.value[0], &fp.value[1]); }
                else if(p.type == uint32_t(MaterialValueType::TEXTURE)) {
                    MaterialFileTexture t{};
                    const auto key = textureKeys.locate(p.key);
                    if(key != textureKeys.end() && p.tex.image >= 0) {
                        const yr::String& vp = *texturePaths.find(yr::Pair<int, bool>{ p.tex.image, key->second });
                        strings.add(vp, &t.pathOffset, &t.pathLength);
                        t.flags |= MATERIAL_TEXTURE_BAKED | (key->second ? MATERIAL_TEXTURE_SRGB : 0u);
                    }
                    else { t.pathOffset = uint32_t(strings.chars.size()); }
                    yr::String source = "image " + yr::String::number(p.tex.image);
                    if(p.tex.image >= 0) {
                        const cgltf_image& img = data->images[p.tex.image];
                        if(img.uri && std::strncmp(img.uri, "data:", 5) != 0) { source = img.uri; }
                        else if(img.name && *img.name) { source = img.name; }
                    }
                    strings.add(source, &t.sourceOffset, &t.sourceLength);
                    t.texCoord = p.tex.texCoord;
                    t.magFilter = p.tex.magFilter; t.minFilter = p.tex.minFilter;
                    t.wrapS = p.tex.wrapS ? p.tex.wrapS : uint32_t(MATERIAL_WRAP_REPEAT);
                    t.wrapT = p.tex.wrapT ? p.tex.wrapT : uint32_t(MATERIAL_WRAP_REPEAT);
                    if(p.tex.transform) { t.flags |= MATERIAL_TEXTURE_TRANSFORM; }
                    t.offset[0] = p.tex.offset[0]; t.offset[1] = p.tex.offset[1];
                    t.rotation = p.tex.rotation;
                    t.scale[0] = p.tex.scale[0]; t.scale[1] = p.tex.scale[1];
                    t.transformTexCoord = p.tex.transformTexCoord >= 0 ? uint32_t(p.tex.transformTexCoord) : p.tex.texCoord;
                    fp.value[0] = uint32_t(fileTex.size());
                    fileTex.pushBack(t);
                }
                fileProps.pushBack(fp);
            }
            MaterialFileHeader h{};
            h.magic = MATERIAL_FILE_MAGIC; h.version = MATERIAL_FILE_VERSION;
            h.propertyCount = uint32_t(fileProps.size()); h.textureCount = uint32_t(fileTex.size()); h.stringBytes = uint32_t(strings.chars.size());
            w.put(&h, sizeof(h));
            w.put(fileProps.data(), fileProps.size() * sizeof(MaterialFileProperty));
            w.put(fileTex.data(), fileTex.size() * sizeof(MaterialFileTexture));
            w.put(strings.chars.data(), strings.chars.size());
            w.pad4();
            if(!writeFile(outDir / "materials" / (name + ".yrmat").cStr(), w.bytes.data(), w.bytes.size())) { return false; }
            return true;
        };
        for(size_t i = 0; i < data->materials_count; ++i) {
            const yr::String name = outName(i, data->materials[i].name);
            if(!writeMaterial(materialProps[i], name)) { return false; }
            list << args.bundle.cStr() << " zstd MATERIAL " << materialPaths[i].cStr() << " materials/" << name.cStr() << ".yrmat\n";
        }
        const yr::String defaultMaterialPath = args.path + "/materials/default";
        if(needDefaultMaterial) {
            if(!writeMaterial({}, "default")) { return false; }
            list << args.bundle.cStr() << " zstd MATERIAL " << defaultMaterialPath.cStr() << " materials/default.yrmat\n";
        }

        // ---- 산출 메시 목록
        yr::Array<OutMesh> outMeshes;
        yr::Array<const cgltf_node*> sceneRoots;
        {
            const cgltf_scene* scene = data->scene ? data->scene : (data->scenes_count ? &data->scenes[0] : nullptr);
            if(scene) { for(size_t i = 0; i < scene->nodes_count; ++i) { sceneRoots.pushBack(scene->nodes[i]); } }
            else { for(size_t i = 0; i < data->nodes_count; ++i) { if(!data->nodes[i].parent) { sceneRoots.pushBack(&data->nodes[i]); } } }
        }
        if(args.flatten) {
            OutMesh m;
            m.name = stem.clone();
            yr::Array<const cgltf_node*> stack;
            for(size_t i = sceneRoots.size(); i-- > 0;) { stack.pushBack(sceneRoots[i]); }
            while(!stack.empty()) {
                const cgltf_node* n = stack.back(); stack.popBack();
                if(n->mesh) {
                    for(size_t p = 0; p < n->mesh->primitives_count; ++p) {
                        Instance inst;
                        inst.prim = &n->mesh->primitives[p];
                        inst.hasMatrix = true;
                        cgltf_node_transform_world(n, inst.matrix);
                        m.instances.pushBack(inst);
                    }
                }
                for(size_t c = n->children_count; c-- > 0;) { stack.pushBack(n->children[c]); }
            }
            outMeshes.pushBack(std::move(m));
        }
        else {
            for(size_t i = 0; i < data->meshes_count; ++i) {
                OutMesh m;
                m.name = outName(i, data->meshes[i].name);
                for(size_t p = 0; p < data->meshes[i].primitives_count; ++p) { Instance inst; inst.prim = &data->meshes[i].primitives[p]; m.instances.pushBack(inst); }
                outMeshes.pushBack(std::move(m));
            }
        }

        // ---- 메시 굽기
        yr::Array<yr::Array<yr::String>> meshSlots(outMeshes.size());   // 메시마다 칸 → 머티리얼 경로
        yr::Array<yr::String> meshPaths(outMeshes.size());
        for(size_t om = 0; om < outMeshes.size(); ++om) {
            const OutMesh& mesh = outMeshes[om];
            yr::Array<Vtx> vtx;
            yr::Array<uint32_t> idx;
            struct PartInfo { uint32_t first, count, slot; };
            yr::Array<PartInfo> parts;
            yr::Array<const cgltf_material*> slotMaterials;
            for(const Instance& inst : mesh.instances) {
                const cgltf_primitive& prim = *inst.prim;
                if(prim.type != cgltf_primitive_type_triangles && prim.type != cgltf_primitive_type_triangle_strip && prim.type != cgltf_primitive_type_triangle_fan) {
                    std::fprintf(stderr, "yr_gltf: 메시 %s: 삼각형이 아닌 primitive(점·선)는 받지 않습니다\n", mesh.name.cStr());
                    return false;
                }
                if(prim.has_draco_mesh_compression) { std::fprintf(stderr, "yr_gltf: Draco 압축은 받지 않습니다\n"); return false; }
                const cgltf_accessor* acc[8] = {};
                for(size_t a = 0; a < prim.attributes_count; ++a) {
                    const cgltf_attribute& at = prim.attributes[a];
                    if(at.type == cgltf_attribute_type_position && at.index == 0) { acc[0] = at.data; }
                    else if(at.type == cgltf_attribute_type_normal && at.index == 0) { acc[1] = at.data; }
                    else if(at.type == cgltf_attribute_type_tangent && at.index == 0) { acc[2] = at.data; }
                    else if(at.type == cgltf_attribute_type_texcoord && at.index == 0) { acc[3] = at.data; }
                    else if(at.type == cgltf_attribute_type_texcoord && at.index == 1) { acc[4] = at.data; }
                    else if(at.type == cgltf_attribute_type_color && at.index == 0) { acc[5] = at.data; }
                    else if(at.type == cgltf_attribute_type_joints && at.index == 0) { acc[6] = at.data; }
                    else if(at.type == cgltf_attribute_type_weights && at.index == 0) { acc[7] = at.data; }
                }
                if(!acc[0]) { std::fprintf(stderr, "yr_gltf: 메시 %s: POSITION 이 없는 primitive\n", mesh.name.cStr()); return false; }
                const size_t count = acc[0]->count;
                yr::Array<Vtx> pv(count);
                for(Vtx& v : pv) {
                    std::memset(&v, 0, sizeof(v));
                    v.col[0] = v.col[1] = v.col[2] = v.col[3] = 1.0f;
                }
                const size_t comps[8] = { 3, 3, 4, 2, 2, 4, 4, 4 };
                for(int a = 0; a < 8; ++a) {
                    if(!acc[a]) { continue; }
                    if(acc[a]->count != count) { std::fprintf(stderr, "yr_gltf: 메시 %s: 속성 개수가 POSITION 과 다릅니다\n", mesh.name.cStr()); return false; }
                    const size_t n = cgltf_num_components(acc[a]->type);
                    yr::Array<float> f(count * n);
                    if(cgltf_accessor_unpack_floats(acc[a], f.data(), f.size()) != f.size()) { std::fprintf(stderr, "yr_gltf: 메시 %s: 접근자 풀기 실패\n", mesh.name.cStr()); return false; }
                    for(size_t i = 0; i < count; ++i) {
                        float* dst = a == 0 ? pv[i].pos : a == 1 ? pv[i].nrm : a == 2 ? pv[i].tan : a == 3 ? pv[i].uv0 : a == 4 ? pv[i].uv1 : a == 5 ? pv[i].col : a == 6 ? pv[i].jnt : pv[i].wgt;
                        for(size_t c = 0; c < yr::min(n, comps[a]); ++c) { dst[c] = f[i * n + c]; }
                    }
                }
                // 인덱스(없으면 차례), strip·fan 은 목록으로
                yr::Array<uint32_t> src;
                const size_t ic = prim.indices ? prim.indices->count : count;
                src.resize(ic);
                for(size_t i = 0; i < ic; ++i) { src[i] = prim.indices ? uint32_t(cgltf_accessor_read_index(prim.indices, i)) : uint32_t(i); }
                yr::Array<uint32_t> pi;
                if(prim.type == cgltf_primitive_type_triangles) { pi = std::move(src); pi.resize(pi.size() / 3 * 3); }
                else if(prim.type == cgltf_primitive_type_triangle_strip) {
                    for(size_t i = 0; i + 2 < src.size(); ++i) {
                        if(i % 2 == 0) { pi.pushBack(src[i]); pi.pushBack(src[i + 1]); pi.pushBack(src[i + 2]); }
                        else { pi.pushBack(src[i + 1]); pi.pushBack(src[i]); pi.pushBack(src[i + 2]); }
                    }
                }
                else {
                    for(size_t i = 1; i + 1 < src.size(); ++i) { pi.pushBack(src[i]); pi.pushBack(src[i + 1]); pi.pushBack(src[0]); }
                }
                for(uint32_t i : pi) { if(i >= count) { std::fprintf(stderr, "yr_gltf: 메시 %s: 인덱스가 정점 밖\n", mesh.name.cStr()); return false; } }
                // 없는 법선·접선: 모서리로 풀어 만들고 다시 잇기
                const bool makeNormal = needNormal && !acc[1];
                int tangentUv = 0;
                if(prim.material && prim.material->normal_texture.texture) { tangentUv = prim.material->normal_texture.texcoord == 1 ? 1 : 0; }
                const bool makeTangent = needTangent && !acc[2] && acc[tangentUv == 1 ? 4 : 3] != nullptr;
                if(makeNormal || makeTangent) {
                    yr::Array<Vtx> corners(pi.size());
                    for(size_t i = 0; i < pi.size(); ++i) { corners[i] = pv[pi[i]]; }
                    if(makeNormal) {
                        for(size_t t = 0; t + 2 < corners.size(); t += 3) {
                            const float* p0 = corners[t].pos; const float* p1 = corners[t + 1].pos; const float* p2 = corners[t + 2].pos;
                            const float e1[3] = { p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2] }, e2[3] = { p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2] };
                            float n[3] = { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0] };
                            const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                            if(l > 0) { n[0] /= l; n[1] /= l; n[2] /= l; }
                            for(int c = 0; c < 3; ++c) { std::memcpy(corners[t + c].nrm, n, sizeof(n)); }
                        }
                    }
                    if(makeTangent) {
                        MikkCorners mc{ &corners, tangentUv };
                        SMikkTSpaceInterface mi{};
                        mi.m_getNumFaces = [](const SMikkTSpaceContext* c) { return int(((MikkCorners*)c->m_pUserData)->corners->size() / 3); };
                        mi.m_getNumVerticesOfFace = [](const SMikkTSpaceContext*, const int) { return 3; };
                        mi.m_getPosition = [](const SMikkTSpaceContext* c, float out[], const int f, const int v) {
                            std::memcpy(out, (*((MikkCorners*)c->m_pUserData)->corners)[size_t(f) * 3 + size_t(v)].pos, 12);
                        };
                        mi.m_getNormal = [](const SMikkTSpaceContext* c, float out[], const int f, const int v) {
                            std::memcpy(out, (*((MikkCorners*)c->m_pUserData)->corners)[size_t(f) * 3 + size_t(v)].nrm, 12);
                        };
                        mi.m_getTexCoord = [](const SMikkTSpaceContext* c, float out[], const int f, const int v) {
                            const MikkCorners* m = (const MikkCorners*)c->m_pUserData;
                            const Vtx& x = (*m->corners)[size_t(f) * 3 + size_t(v)];
                            // MikkTSpace 는 v 가 위(OpenGL), glTF 는 v 가 아래라 v 를 뒤집어 줍니다(그러지 않으면 종법선 부호가 반대).
                            const float* uv = m->uvSet == 1 ? x.uv1 : x.uv0;
                            out[0] = uv[0];
                            out[1] = 1.0f - uv[1];
                        };
                        mi.m_setTSpaceBasic = [](const SMikkTSpaceContext* c, const float t[], const float sign, const int f, const int v) {
                            Vtx& x = (*((MikkCorners*)c->m_pUserData)->corners)[size_t(f) * 3 + size_t(v)];
                            x.tan[0] = t[0]; x.tan[1] = t[1]; x.tan[2] = t[2]; x.tan[3] = sign;
                        };
                        SMikkTSpaceContext ctx{ &mi, &mc };
                        if(!genTangSpaceDefault(&ctx)) { std::fprintf(stderr, "yr_gltf: 메시 %s: MikkTSpace 실패\n", mesh.name.cStr()); return false; }
                    }
                    yr::Array<uint32_t> remap(corners.size());
                    const size_t unique = meshopt_generateVertexRemap(remap.data(), nullptr, corners.size(), corners.data(), corners.size(), sizeof(Vtx));
                    pv.resize(unique);
                    meshopt_remapVertexBuffer(pv.data(), corners.data(), corners.size(), sizeof(Vtx), remap.data());
                    pi.assign(remap.data(), remap.size());
                }
                // 평탄화: 세계 변환(glTF 좌표에서)
                if(inst.hasMatrix) {
                    const float* m = inst.matrix;
                    const float det = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[4] * (m[1] * m[10] - m[2] * m[9]) + m[8] * (m[1] * m[6] - m[2] * m[5]);
                    // 법선 행렬 = 역전치 3×3 의 수반(크기는 정규화로 지움).
                    const float a = m[0], b = m[4], c = m[8], d = m[1], e = m[5], f = m[9], g = m[2], h = m[6], k = m[10];
                    const float nm[9] = { e * k - f * h, f * g - d * k, d * h - e * g, c * h - b * k, a * k - c * g, b * g - a * h, b * f - c * e, c * d - a * f, a * e - b * d };
                    for(Vtx& v : pv) {
                        const float p[3] = { v.pos[0], v.pos[1], v.pos[2] };
                        for(int r = 0; r < 3; ++r) { v.pos[r] = m[r] * p[0] + m[4 + r] * p[1] + m[8 + r] * p[2] + m[12 + r]; }
                        const float n[3] = { v.nrm[0], v.nrm[1], v.nrm[2] };
                        for(int r = 0; r < 3; ++r) { v.nrm[r] = nm[r * 3] * n[0] + nm[r * 3 + 1] * n[1] + nm[r * 3 + 2] * n[2]; }
                        if(det < 0) { for(int r = 0; r < 3; ++r) { v.nrm[r] = -v.nrm[r]; } }
                        const float t[3] = { v.tan[0], v.tan[1], v.tan[2] };
                        for(int r = 0; r < 3; ++r) { v.tan[r] = m[r] * t[0] + m[4 + r] * t[1] + m[8 + r] * t[2]; }
                        float ln = std::sqrt(v.nrm[0] * v.nrm[0] + v.nrm[1] * v.nrm[1] + v.nrm[2] * v.nrm[2]);
                        if(ln > 0) { for(int r = 0; r < 3; ++r) { v.nrm[r] /= ln; } }
                        float lt = std::sqrt(v.tan[0] * v.tan[0] + v.tan[1] * v.tan[1] + v.tan[2] * v.tan[2]);
                        if(lt > 0) { for(int r = 0; r < 3; ++r) { v.tan[r] /= lt; } }
                        if(det < 0) { v.tan[3] = -v.tan[3]; }
                    }
                    if(det < 0) { for(size_t t = 0; t + 2 < pi.size(); t += 3) { std::swap(pi[t + 1], pi[t + 2]); } }
                }
                // Z 뒤집기 + 배율. 거울 변환은 화면에서 본 감김을 바꾸지 않으므로(glTF 반시계 앞면이 그대로 반시계), 엔진 앞면(시계)이
                // 되게 삼각형마다 두 꼭짓점을 맞바꿉니다(머리 주석 "좌표").
                for(Vtx& v : pv) {
                    v.pos[2] = -v.pos[2];
                    for(int r = 0; r < 3; ++r) { v.pos[r] *= args.scale; }
                    v.nrm[2] = -v.nrm[2];
                    v.tan[2] = -v.tan[2];
                    v.tan[3] = -v.tan[3];
                }
                for(size_t t = 0; t + 2 < pi.size(); t += 3) { std::swap(pi[t + 1], pi[t + 2]); }
                // 이어 붙이기
                const uint32_t base = uint32_t(vtx.size());
                vtx.insert(vtx.end(), pv.begin(), pv.end());
                PartInfo part{ uint32_t(idx.size()), uint32_t(pi.size()), 0 };
                for(uint32_t i : pi) { idx.pushBack(base + i); }
                const auto found = yr::find(slotMaterials.begin(), slotMaterials.end(), prim.material);
                part.slot = uint32_t(found - slotMaterials.begin());
                if(found == slotMaterials.end()) { slotMaterials.pushBack(prim.material); }
                parts.pushBack(part);
            }
            if(parts.empty()) { warnings.pushBack("메시 " + mesh.name + ": primitive 가 없어 내지 않음"); continue; }
            if(vtx.empty() || idx.empty()) { std::fprintf(stderr, "yr_gltf: 메시 %s: 삼각형이 없습니다\n", mesh.name.cStr()); return false; }

            // ---- 순서 최적화·LOD
            const uint32_t partCount = uint32_t(parts.size());
            if(args.optimize) {
                for(const PartInfo& p : parts) {
                    yr::Array<uint32_t> tmp(p.count);
                    meshopt_optimizeVertexCache(tmp.data(), idx.data() + p.first, p.count, vtx.size());
                    meshopt_optimizeOverdraw(idx.data() + p.first, tmp.data(), p.count, vtx[0].pos, vtx.size(), sizeof(Vtx), 1.05f);
                }
            }
            yr::Array<PartInfo> lodParts(parts.clone());          // 단계 × 부분
            yr::Array<float> lodErrors(1, 0.0f);
            const float simplifyScale = meshopt_simplifyScale(vtx[0].pos, vtx.size(), sizeof(Vtx));
            for(uint32_t l = 1; l < args.lods; ++l) {
                float levelError = 0.0f;
                for(uint32_t p = 0; p < partCount; ++p) {
                    const PartInfo& src = parts[p];
                    const size_t target = size_t(double(src.count) * std::pow(double(args.lodRatio), double(l))) / 3 * 3;
                    yr::Array<uint32_t> dst(src.count);
                    float err = 0.0f;
                    const float relError = simplifyScale > 0 ? args.lodError / simplifyScale : 0.0f;
                    size_t n = meshopt_simplify(dst.data(), idx.data() + src.first, src.count, vtx[0].pos, vtx.size(), sizeof(Vtx), target, relError, 0, &err);
                    dst.resize(n);
                    if(args.optimize && n > 0) { meshopt_optimizeVertexCache(dst.data(), dst.data(), n, vtx.size()); }
                    levelError = yr::max(levelError, err * simplifyScale);
                    lodParts.pushBack(PartInfo{ uint32_t(idx.size()), uint32_t(n), src.slot });
                    idx.insert(idx.end(), dst.begin(), dst.end());
                }
                lodErrors.pushBack(levelError);
            }
            if(args.optimize) {
                yr::Array<uint32_t> remap(vtx.size());
                const size_t unique = meshopt_optimizeVertexFetchRemap(remap.data(), idx.data(), idx.size(), vtx.size());
                yr::Array<Vtx> moved(unique);
                meshopt_remapVertexBuffer(moved.data(), vtx.data(), vtx.size(), sizeof(Vtx), remap.data());
                meshopt_remapIndexBuffer(idx.data(), idx.data(), idx.size(), remap.data());
                vtx.swap(moved);
            }

            // ---- 정점 꼴
            yr::Array<VertexElement> layout = profile.clone();
            yr::Array<uint32_t> offsets(layout.size());
            uint32_t stride = 0;
            if(!args.cpuOnly) {
                for(VertexElement& e : layout) {
                    // 부호 없는 정규화 칸에 [0, 1] 밖 값이 있으면 그 칸만 F32 로.
                    if(e.normalized && (e.type == VT_U8 || e.type == VT_U16)) {
                        bool inside = true;
                        for(const Vtx& v : vtx) {
                            const float* s = e.semantic == 3 ? v.uv0 : e.semantic == 4 ? v.uv1 : e.semantic == 5 ? v.col : e.semantic == 7 ? v.wgt : nullptr;
                            if(!s) { continue; }
                            for(uint32_t c = 0; c < e.components; ++c) { inside = inside && s[c] >= 0.0f && s[c] <= 1.0f; }
                        }
                        if(!inside) {
                            warnings.pushBack("메시 " + mesh.name + ": 정규화 칸이 [0, 1] 밖이라 F32 로 남김(의미 " + yr::String::number(e.semantic) + ")");
                            e.type = VT_F32; e.normalized = false;
                        }
                    }
                }
                for(size_t i = 0; i < layout.size(); ++i) {
                    const uint32_t scalar = (layout[i].type == VT_F32 || layout[i].type == VT_I32 || layout[i].type == VT_U32) ? 4 : (layout[i].type == VT_I16 || layout[i].type == VT_U16) ? 2 : 1;
                    offsets[i] = stride;
                    stride += (scalar * layout[i].components + 3) / 4 * 4;
                }
            }
            const uint32_t vcount = uint32_t(vtx.size());
            const uint32_t indexSize = (args.cpuOnly || args.index32 || vcount >= 65536) ? 4 : 2;

            // ---- 경계
            auto partBounds = [&](uint32_t first, uint32_t count) {
                BoundsBuilder b;
                for(uint32_t i = first; i < first + count; ++i) { b.add(vtx[idx[i]].pos); }
                float r2 = 0;
                for(uint32_t i = first; i < first + count; ++i) { b.radius(vtx[idx[i]].pos, &r2); }
                return b.finish(r2);
            };
            BoundsBuilder all;
            for(const PartInfo& p : parts) { for(uint32_t i = p.first; i < p.first + p.count; ++i) { all.add(vtx[idx[i]].pos); } }
            float allR2 = 0;
            for(const PartInfo& p : parts) { for(uint32_t i = p.first; i < p.first + p.count; ++i) { all.radius(vtx[idx[i]].pos, &allR2); } }

            // ---- 쓰기
            MeshFileHeader h{};
            h.magic = MESH_FILE_MAGIC; h.version = MESH_FILE_VERSION;
            h.flags = (args.cpuOnly ? 0u : uint32_t(MESH_FILE_GPU)) | ((args.cpuOnly || args.cpuCopy) ? uint32_t(MESH_FILE_CPU_COPY) : 0u);
            h.vertexCount = vcount;
            h.vertexStride = stride;
            h.attributeCount = args.cpuOnly ? 0 : uint32_t(layout.size());
            h.positionOffset = 0;
            h.positionFormat = POSITION_FLOAT3;
            for(size_t i = 0; i < layout.size(); ++i) { if(layout[i].semantic == 0) { h.positionOffset = offsets[i]; } }
            if(args.cpuOnly) { h.positionOffset = 0; }
            h.indexCount = uint32_t(idx.size());
            h.indexSize = indexSize;
            h.partCount = partCount;
            h.lodCount = args.lods;
            h.materialSlotCount = uint32_t(slotMaterials.size());
            h.bounds = all.finish(allR2);
            ByteWriter w;
            w.put(&h, sizeof(h));
            if(!args.cpuOnly) {
                for(size_t i = 0; i < layout.size(); ++i) {
                    MeshFileAttribute a{ layout[i].semantic, layout[i].type, layout[i].components, layout[i].normalized ? 1u : 0u, offsets[i] };
                    w.put(&a, sizeof(a));
                }
            }
            for(uint32_t l = 0; l < args.lods; ++l) { MeshFileLod fl{ lodErrors[l], 0 }; w.put(&fl, sizeof(fl)); }
            for(uint32_t l = 0; l < args.lods; ++l) {
                for(uint32_t p = 0; p < partCount; ++p) {
                    const PartInfo& pi = lodParts[size_t(l) * partCount + p];
                    MeshFilePart fp{ pi.first, pi.count, pi.slot, 0, pi.count ? partBounds(pi.first, pi.count) : partBounds(parts[p].first, parts[p].count) };
                    w.put(&fp, sizeof(fp));
                }
            }
            if(!args.cpuOnly) {
                yr::Array<uint8_t> vb(size_t(vcount) * stride, 0);
                for(uint32_t vi = 0; vi < vcount; ++vi) {
                    const Vtx& v = vtx[vi];
                    for(size_t i = 0; i < layout.size(); ++i) {
                        const VertexElement& e = layout[i];
                        const float* s = e.semantic == 0 ? v.pos : e.semantic == 1 ? v.nrm : e.semantic == 2 ? v.tan : e.semantic == 3 ? v.uv0 :
                                         e.semantic == 4 ? v.uv1 : e.semantic == 5 ? v.col : e.semantic == 6 ? v.jnt : v.wgt;
                        const uint32_t srcComps = e.semantic == 0 || e.semantic == 1 ? 3 : (e.semantic == 3 || e.semantic == 4) ? 2 : 4;
                        uint8_t* dst = vb.data() + size_t(vi) * stride + offsets[i];
                        for(uint32_t c = 0; c < e.components; ++c) {
                            const float x = c < srcComps ? s[c] : 0.0f;
                            if(e.type == VT_F32) { std::memcpy(dst + c * 4, &x, 4); }
                            else if(e.type == VT_I16) { const int16_t q = int16_t(e.normalized ? meshopt_quantizeSnorm(x, 16) : int(std::lround(x))); std::memcpy(dst + c * 2, &q, 2); }
                            else if(e.type == VT_U16) { const uint16_t q = uint16_t(e.normalized ? meshopt_quantizeUnorm(x, 16) : int(std::lround(x))); std::memcpy(dst + c * 2, &q, 2); }
                            else if(e.type == VT_I8) { const int8_t q = int8_t(e.normalized ? meshopt_quantizeSnorm(x, 8) : int(std::lround(x))); std::memcpy(dst + c, &q, 1); }
                            else if(e.type == VT_U8) { const uint8_t q = uint8_t(e.normalized ? meshopt_quantizeUnorm(x, 8) : int(std::lround(x))); std::memcpy(dst + c, &q, 1); }
                            else if(e.type == VT_I32) { const int32_t q = int32_t(std::lround(x)); std::memcpy(dst + c * 4, &q, 4); }
                            else if(e.type == VT_U32) { const uint32_t q = uint32_t(std::lround(x)); std::memcpy(dst + c * 4, &q, 4); }
                        }
                    }
                }
                w.put(vb.data(), vb.size());
                if(indexSize == 2) { for(uint32_t i : idx) { const uint16_t s = uint16_t(i); w.put(&s, 2); } }
                else { w.put(idx.data(), idx.size() * 4); }
                w.pad4();
            }
            if(args.cpuOnly || args.cpuCopy) {
                for(const Vtx& v : vtx) { w.put(v.pos, 12); }
                w.put(idx.data(), idx.size() * 4);
            }
            if(!writeFile(outDir / "meshes" / (mesh.name + ".yrmesh").cStr(), w.bytes.data(), w.bytes.size())) { return false; }
            meshPaths[om] = args.path + "/meshes/" + mesh.name;
            list << args.bundle.cStr() << " zstd MESH " << meshPaths[om].cStr() << " meshes/" << mesh.name.cStr() << ".yrmesh\n";
            for(const cgltf_material* m : slotMaterials) { meshSlots[om].pushBack(m ? materialPaths[size_t(m - data->materials)].clone() : defaultMaterialPath.clone()); }
            if(args.noModel) {
                yr::String slots = "# 칸 → 머티리얼 경로(yr_gltf)\n";
                for(size_t s = 0; s < meshSlots[om].size(); ++s) { slots += yr::String::number(s) + " " + meshSlots[om][s] + "\n"; }
                if(!writeFile(outDir / "meshes" / (mesh.name + ".slots").cStr(), slots.data(), slots.size())) { return false; }
            }
        }

        // ---- 모델
        if(!args.noModel) {
            StringPool strings;
            yr::Array<ModelFileMesh> fileMeshes;
            yr::Array<ModelFileSlot> fileSlots;
            yr::Array<ModelFileNode> fileNodes;
            yr::Array<uint32_t> meshEntry(outMeshes.size(), MODEL_FILE_NONE);
            for(size_t m = 0; m < outMeshes.size(); ++m) {
                if(meshPaths[m].empty()) { continue; }
                ModelFileMesh fm{};
                strings.add(meshPaths[m], &fm.pathOffset, &fm.pathLength);
                fm.firstSlot = uint32_t(fileSlots.size());
                fm.slotCount = uint32_t(meshSlots[m].size());
                for(const yr::String& s : meshSlots[m]) { ModelFileSlot fs{}; strings.add(s, &fs.pathOffset, &fs.pathLength); fileSlots.pushBack(fs); }
                meshEntry[m] = uint32_t(fileMeshes.size());
                fileMeshes.pushBack(fm);
            }
            struct Pending { const cgltf_node* node; uint32_t parent; };
            yr::Array<Pending> stack;
            for(size_t i = sceneRoots.size(); i-- > 0;) { stack.pushBack(Pending{ sceneRoots[i], MODEL_FILE_NONE }); }
            while(!stack.empty()) {
                const Pending p = stack.back(); stack.popBack();
                const cgltf_node* n = p.node;
                ModelFileNode fn{};
                strings.add(n->name ? n->name : "", &fn.nameOffset, &fn.nameLength);
                fn.parent = p.parent;
                fn.mesh = n->mesh ? meshEntry[size_t(n->mesh - data->meshes)] : MODEL_FILE_NONE;
                if(n->has_matrix) { decompose(n->matrix, fn.translation, fn.rotation, fn.scale); }
                else {
                    for(int k = 0; k < 3; ++k) { fn.translation[k] = n->has_translation ? n->translation[k] : 0.0f; fn.scale[k] = n->has_scale ? n->scale[k] : 1.0f; }
                    for(int k = 0; k < 4; ++k) { fn.rotation[k] = n->has_rotation ? n->rotation[k] : (k == 3 ? 1.0f : 0.0f); }
                }
                fn.translation[2] = -fn.translation[2];
                for(int k = 0; k < 3; ++k) { fn.translation[k] *= args.scale; }
                fn.rotation[0] = -fn.rotation[0];
                fn.rotation[1] = -fn.rotation[1];
                const uint32_t self = uint32_t(fileNodes.size());
                fileNodes.pushBack(fn);
                for(size_t c = n->children_count; c-- > 0;) { stack.pushBack(Pending{ n->children[c], self }); }
            }
            ModelFileHeader h{};
            h.magic = MODEL_FILE_MAGIC; h.version = MODEL_FILE_VERSION;
            h.meshCount = uint32_t(fileMeshes.size()); h.slotCount = uint32_t(fileSlots.size()); h.nodeCount = uint32_t(fileNodes.size());
            h.stringBytes = uint32_t(strings.chars.size());
            ByteWriter w;
            w.put(&h, sizeof(h));
            w.put(fileMeshes.data(), fileMeshes.size() * sizeof(ModelFileMesh));
            w.put(fileSlots.data(), fileSlots.size() * sizeof(ModelFileSlot));
            w.put(fileNodes.data(), fileNodes.size() * sizeof(ModelFileNode));
            w.put(strings.chars.data(), strings.chars.size());
            w.pad4();
            if(!writeFile(outDir / (stem + ".yrmodel").cStr(), w.bytes.data(), w.bytes.size())) { return false; }
            list << args.bundle.cStr() << " zstd MODEL " << args.path.cStr() << " " << stem.cStr() << ".yrmodel\n";
        }

        for(const yr::String& s : warnings) { std::fprintf(stderr, "yr_gltf: 알림: %s\n", s.cStr()); }
        const std::string listStr = list.str();
        *listText = yr::StringView(listStr.data(), listStr.size());
        return true;
    }

    yr::String makeDepfile(const yr::String& output, const yr::Array<yr::String>& dependencies) {
        auto escape = [](yr::StringView s) {
            yr::String r;
            for(char c : s) { if(c == ' ') { r += '\\'; } if(c == '\\') { r += '/'; continue; } r += c; }
            return r;
        };
        yr::String d = escape(output) + ":";
        for(const yr::String& p : dependencies) { d += " \\\n  " + escape(p); }
        return d + "\n";
    }
}

int main(int argc, char** argv) {
    yrgl::Args a;
    if(!yrgl::parseArgs(argc, argv, &a)) { return yrgl::usage(); }
    const fs::path outDir = fs::u8path(a.outDir.cStr());
    yr::String stem = fs::u8path(a.input.cStr()).stem().u8string().c_str();
    for(char& c : stem) { if(c >= 'A' && c <= 'Z') { c = char(c - 'A' + 'a'); } if(c == ' ') { c = '_'; } }
    const fs::path listPath = outDir / (stem + ".yrpack.lst").cStr();
    yr::Array<yr::String> deps;
    yr::String listText;
    bool ok = yrgl::bake(a, &deps, &listText);
    ok = ok && yrgl::writeFile(listPath, listText.data(), listText.size());
    if(ok && !a.depfile.empty()) {
        const yr::String d = yrgl::makeDepfile(listPath.u8string().c_str(), deps);
        ok = yrgl::writeFile(fs::u8path(a.depfile.cStr()), d.data(), d.size());
    }
    if(!ok) {
        std::error_code ec;
        fs::remove(listPath, ec);
        return 1;
    }
    return 0;
}
