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
// 산출(-o 폴더 안): <이름>.yrmodel, meshes/<메시>.yrmesh, materials/<머티리얼>.yrmat, textures/<텍스처>.ktx2, anims/<애니메이션>.yranim
//   (spec-58 AN1, 모델을 낼 때만), <이름>.yrpack.lst.
//   <이름> 은 입력 파일 이름(확장자 뺌). 산출 이름은 <glTF 번호>_<이름> 을 ASCII 소문자로 접은 것입니다(이름이 없으면 번호만).
//   가상 경로: 모델 <path>, 메시 <path>/meshes/<메시>, 머티리얼 <path>/materials/<머티리얼>, 텍스처 <path>/textures/<이미지>_<srgb|linear>.
//   목록 파일 줄은 yr_pack 목록 문법(파일 경로는 목록 파일의 폴더 기준)입니다. 텍스처는 KTX2 안에서 zstd 로 압축되므로 코덱 none.
//
//
// 변환(cgltf 읽기·좌표·정점 꼴·접선·양자화·머티리얼 옮기기)은 엔진 src/scene/yr_gltf_import(bakeGltf, spec-54 GL1)이 하고 이 도구는
// 인자·기술 읽기·파일 읽기·KTX2 굽기·순서 최적화와 LOD(메시 걸이)·파일과 목록 쓰기만 합니다. 좌표·정점 꼴·머티리얼 규칙은 그 헤더 머리 주석.
//
// 같은 입력이면 같은 출력입니다(시각·절대 경로가 산출에 들어가지 않음). 실패하면 목록 파일을 지우고 1 로 끝납니다.

#include <meshoptimizer/meshoptimizer.h>

#include "yr_array.h"
#include "yr_algorithm.h"
#include "yr_map.h"
#include "yr_mesh_format.h"
#include "yr_string.h"
#include "../../src/scene/yr_gltf_import.h"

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

    // VertexType(yr_gfx_resource.h)의 값. 도구는 gfx 헤더를 넣지 않으므로 값만 둡니다(yr_mesh_asset.cpp 가 대조).
    enum : uint32_t { VT_F32 = 0, VT_I8 = 1, VT_I16 = 2, VT_I32 = 3, VT_U8 = 4, VT_U16 = 5, VT_U32 = 6 };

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
    using VertexElement = yr::GltfVertexElement;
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

    bool writeFile(const fs::path& p, const void* data, size_t size) {
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
        std::ofstream o(p, std::ios::binary | std::ios::trunc);
        if(!o) { std::fprintf(stderr, "yr_gltf: 쓸 수 없습니다: %s\n", p.u8string().c_str()); return false; }
        o.write((const char*)data, std::streamsize(size));
        return bool(o);
    }

    /// 파일 읽기 콜백(bakeGltf 의 바깥 버퍼): glTF 파일 폴더 기준으로 읽고 depfile 에 적습니다.
    struct ReadContext {
        fs::path baseDir;
        yr::Array<yr::String>* deps;
    };
    bool readFile(void* user, yr::StringView path, yr::Array<uint8_t>* out) {
        ReadContext* c = (ReadContext*)user;
        const fs::path p = c->baseDir / fs::u8path(yr::String(path.data(), path.size()).cStr());
        c->deps->pushBack(p.u8string().c_str());
        std::ifstream in(p, std::ios::binary);
        if(!in) { return false; }
        in.seekg(0, std::ios::end);
        const std::streamoff n = in.tellg();
        in.seekg(0);
        out->resize(size_t(n));
        if(n > 0) { in.read((char*)out->data(), n); }
        return bool(in);
    }

    /// 메시 걸이: meshoptimizer 순서 최적화(--optimize)·단순화 LOD(--lod). 쓰지 않는 정점은 빠집니다.
    bool optimizeMesh(void* user, yr::StringView, yr::Array<GltfBakeVertex>* vertices, yr::Array<uint32_t>* indices, const yr::Array<GltfBakePart>& parts,
                      yr::Array<GltfBakePart>* lodParts, yr::Array<float>* lodErrors, yr::String*) {
        const Args& args = *(const Args*)user;
        yr::Array<GltfBakeVertex>& vtx = *vertices;
        yr::Array<uint32_t>& idx = *indices;
        const uint32_t partCount = uint32_t(parts.size());
        if(args.optimize) {
            for(const GltfBakePart& p : parts) {
                yr::Array<uint32_t> tmp(p.count);
                meshopt_optimizeVertexCache(tmp.data(), idx.data() + p.first, p.count, vtx.size());
                meshopt_optimizeOverdraw(idx.data() + p.first, tmp.data(), p.count, vtx[0].pos, vtx.size(), sizeof(GltfBakeVertex), 1.05f);
            }
        }
        const float simplifyScale = meshopt_simplifyScale(vtx[0].pos, vtx.size(), sizeof(GltfBakeVertex));
        for(uint32_t l = 1; l < args.lods; ++l) {
            float levelError = 0.0f;
            for(uint32_t p = 0; p < partCount; ++p) {
                const GltfBakePart& src = parts[p];
                const size_t target = size_t(double(src.count) * std::pow(double(args.lodRatio), double(l))) / 3 * 3;
                yr::Array<uint32_t> dst(src.count);
                float err = 0.0f;
                const float relError = simplifyScale > 0 ? args.lodError / simplifyScale : 0.0f;
                size_t n = meshopt_simplify(dst.data(), idx.data() + src.first, src.count, vtx[0].pos, vtx.size(), sizeof(GltfBakeVertex), target, relError, 0, &err);
                dst.resize(n);
                if(args.optimize && n > 0) { meshopt_optimizeVertexCache(dst.data(), dst.data(), n, vtx.size()); }
                levelError = yr::max(levelError, err * simplifyScale);
                lodParts->pushBack(GltfBakePart{ uint32_t(idx.size()), uint32_t(n), src.slot });
                idx.insert(idx.end(), dst.begin(), dst.end());
            }
            lodErrors->pushBack(levelError);
        }
        if(args.optimize) {
            yr::Array<uint32_t> remap(vtx.size());
            const size_t unique = meshopt_optimizeVertexFetchRemap(remap.data(), idx.data(), idx.size(), vtx.size());
            yr::Array<GltfBakeVertex> moved(unique);
            meshopt_remapVertexBuffer(moved.data(), vtx.data(), vtx.size(), sizeof(GltfBakeVertex), remap.data());
            meshopt_remapIndexBuffer(idx.data(), idx.data(), idx.size(), remap.data());
            vtx.swap(moved);
        }
        return true;
    }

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
        GltfBakeProfile profile;
        profile.vertex = descs[0].vertex.clone();
        for(const Descriptor& d : descs) {
            for(const auto& t : d.textures) {
                const auto r = profile.textures.tryEmplace(t.first.clone(), t.second);
                if(!r.second && *r.first != t.second) { std::fprintf(stderr, "yr_gltf: 텍스처 %s 의 색 공간이 기술끼리 다릅니다\n", t.first.cStr()); return false; }
            }
            for(const yr::String& v : d.values) { profile.values.insert(v.clone()); }
            for(const yr::String& m : d.alpha) { profile.alpha.insert(m.clone()); }
            profile.doubleSided = profile.doubleSided || d.doubleSided;
        }

        // ---- glTF
        const fs::path inputPath = fs::u8path(args.input.cStr());
        const fs::path baseDir = inputPath.parent_path();
        yr::Array<uint8_t> input;
        {
            std::ifstream in(inputPath, std::ios::binary);
            if(in) {
                in.seekg(0, std::ios::end);
                const std::streamoff n = in.tellg();
                in.seekg(0);
                input.resize(size_t(n));
                if(n > 0) { in.read((char*)input.data(), n); }
            }
            if(!in || input.empty()) { std::fprintf(stderr, "yr_gltf: glTF 를 읽을 수 없습니다: %s\n", args.input.cStr()); return false; }
        }
        deps->pushBack(args.input.clone());
        yr::String stem = inputPath.stem().u8string().c_str();
        for(char& c : stem) { if(c >= 'A' && c <= 'Z') { c = char(c - 'A' + 'a'); } if(c == ' ') { c = '_'; } }
        ReadContext readContext{ baseDir, deps };
        GltfBakeOptions options;
        options.profile = &profile;
        options.path = args.path;
        options.name = stem;
        options.read = readFile;
        options.readUser = &readContext;
        options.meshHook = optimizeMesh;
        options.hookUser = (void*)&args;
        options.scale = args.scale;
        options.noModel = args.noModel;
        options.flatten = args.flatten;
        options.cpuCopy = args.cpuCopy;
        options.cpuOnly = args.cpuOnly;
        options.index32 = args.index32;
        GltfBakeResult result;
        if(!bakeGltf(input.data(), input.size(), options, &result)) {
            std::fprintf(stderr, "yr_gltf: %s: %s\n", args.input.cStr(), result.error.cStr());
            return false;
        }
        const fs::path outDir = fs::u8path(args.outDir.cStr());
        std::ostringstream list;
        list << "# yr_gltf " << inputPath.filename().u8string() << " (손으로 고치지 마십시오)\n";

        // ---- 텍스처 굽기(ktx create)
        const fs::path tmpDir = outDir / ".yr_gltf_tmp";
        for(const GltfBakeTexture& t : result.textures) {
            fs::path source;
            if(!t.uri.empty()) {
                source = baseDir / fs::u8path(t.uri.cStr());
                deps->pushBack(source.u8string().c_str());
            }
            else {
                source = tmpDir / (yr::String::number(t.image) + t.extension).cStr();
                if(!writeFile(source, t.bytes.data(), t.bytes.size())) { return false; }
            }
            const fs::path out = outDir / "textures" / (t.name + ".ktx2").cStr();
            std::error_code ec;
            fs::create_directories(out.parent_path(), ec);
            yr::String cmd = "\"" + args.ktx + "\" create --format " + (t.srgb ? "R8G8B8A8_SRGB --assign-tf srgb" : "R8G8B8A8_UNORM --assign-tf linear") +
                " --encode uastc --generate-mipmap --zstd 18 \"" + source.u8string().c_str() + "\" \"" + out.u8string().c_str() + "\"";
#ifdef _WIN32
            cmd = "\"" + cmd + "\"";   // cmd /c 가 바깥 따옴표 한 쌍을 벗깁니다.
#endif
            if(std::system(cmd.cStr()) != 0) { std::fprintf(stderr, "yr_gltf: ktx create 실패(이미지 %d): %s\n", int(t.image), source.u8string().c_str()); return false; }
            list << args.bundle.cStr() << " none TEXTURE " << t.path.cStr() << " textures/" << t.name.cStr() << ".ktx2\n";
        }
        { std::error_code ec; fs::remove_all(tmpDir, ec); }

        // ---- 머티리얼·메시·칸 글·모델 쓰기
        for(const GltfBakeFile& f : result.files) {
            if(!writeFile(outDir / fs::u8path(f.file.cStr()), f.bytes.data(), f.bytes.size())) { return false; }
            const char* kind = f.kind == GltfBakeKind::MATERIAL ? "MATERIAL" : f.kind == GltfBakeKind::MESH ? "MESH" : f.kind == GltfBakeKind::MODEL ? "MODEL" : f.kind == GltfBakeKind::ANIM_CLIP ? "ANIM_CLIP" : nullptr;
            if(kind) { list << args.bundle.cStr() << " zstd " << kind << " " << f.path.cStr() << " " << f.file.cStr() << "\n"; }
        }

        for(const yr::String& s : result.warnings) { std::fprintf(stderr, "yr_gltf: 알림: %s\n", s.cStr()); }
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
