#include "yr_gltf_import.h"

// 바깥 소스(externals/, 원본 그대로): cgltf v1.15(구현은 여기서), meshoptimizer v1.3(양자화·정점 다시 잇기), mikktspace 3e895b4(접선).
#define CGLTF_IMPLEMENTATION
// 바깥 헤더는 원본 그대로 두고 이 include 에서만 경고를 끕니다(yr_ktx2.cpp 와 같음).
#if defined(_MSC_VER) && !defined(__clang__)
#   pragma warning(push, 0)
#elif defined(__clang__) || defined(__GNUC__)
#   pragma GCC diagnostic push
#   pragma GCC diagnostic ignored "-Wall"
#   pragma GCC diagnostic ignored "-Wextra"
#endif
#include "../../externals/cgltf/cgltf.h"
#include "../../externals/meshoptimizer/meshoptimizer.h"
#include "../../externals/mikktspace/mikktspace.h"
#if defined(_MSC_VER) && !defined(__clang__)
#   pragma warning(pop)
#elif defined(__clang__) || defined(__GNUC__)
#   pragma GCC diagnostic pop
#endif

#include "../core/yr_algorithm.h"
#include "../core/yr_anim_format.h"
#include "../core/yr_material_format.h"
#include "../core/yr_mesh_format.h"
#include "../core/yr_model_format.h"

#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace yr {

    namespace {
        // VertexType·MeshPositionFormat(yr_gfx_resource.h)의 값. gfx 헤더를 넣지 않으므로 값만 둡니다(yr_mesh_asset.cpp 가 대조).
        enum : uint32_t { VT_F32 = 0, VT_I8 = 1, VT_I16 = 2, VT_I32 = 3, VT_U8 = 4, VT_U16 = 5, VT_U32 = 6 };
        constexpr uint32_t POSITION_FLOAT3 = 0;

        // ---------------------------------------------------------------- 바이트·글자 칸
        class ByteWriter {
        public:
            Array<uint8_t> bytes;
            void put(const void* p, size_t n) { bytes.insert(bytes.end(), (const uint8_t*)p, (const uint8_t*)p + n); }
            void pad4() { while (bytes.size() % 4) { bytes.pushBack(0); } }
        };
        class StringPool {
        public:
            String chars;
            void add(StringView s, uint32_t* offset, uint32_t* length) { *offset = uint32_t(chars.size()); *length = uint32_t(s.size()); chars += s; }
        };

        /// 경계: 점을 더하고 AABB + 구(AABB 중심, 가장 먼 점까지)를 냅니다. 구는 두 번째 걸음에서 셉니다.
        class BoundsBuilder {
        public:
            float mn[3] = { 0, 0, 0 }, mx[3] = { 0, 0, 0 };
            bool any = false;
            void add(const float* p) {
                if (!any) { for (int k = 0; k < 3; ++k) { mn[k] = mx[k] = p[k]; } any = true; return; }
                for (int k = 0; k < 3; ++k) { mn[k] = yr::min(mn[k], p[k]); mx[k] = yr::max(mx[k], p[k]); }
            }
            /// add 를 다 한 뒤 같은 점들로 반지름을 셉니다.
            void radius(const float* p, float* r2) const {
                float d2 = 0;
                for (int k = 0; k < 3; ++k) { const float c = (mn[k] + mx[k]) * 0.5f; d2 += (p[k] - c) * (p[k] - c); }
                *r2 = yr::max(*r2, d2);
            }
            MeshBounds finish(float r2) const {
                MeshBounds b{};
                for (int k = 0; k < 3; ++k) { b.aabbMin[k] = mn[k]; b.aabbMax[k] = mx[k]; b.center[k] = (mn[k] + mx[k]) * 0.5f; }
                b.radius = std::sqrt(r2);
                return b;
            }
        };

        /// MikkTSpace 가 모서리(면 × 3) 배열을 읽고 쓰는 자리.
        struct MikkCorners {
            Array<GltfBakeVertex>* corners;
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
            String key;
            uint32_t type = 0;
            float f[4] = { 0, 0, 0, 0 };
            int32_t i = 0;
            String s;
            TextureRef tex;
        };

        /// glTF JSON(jsmn 토큰) 위에서 머티리얼 하나를 속성 목록으로 펼칩니다(키 규칙은 yr_material_format.h).
        class MaterialWalker {
        public:
            const char* js = nullptr;
            const jsmntok_t* tok = nullptr;
            const cgltf_data* data = nullptr;
            Array<Property>* out = nullptr;
            Array<String>* warnings = nullptr;
            /// GltfBakeOptions::textureExtensions.
            bool textureExtensions = false;

            /// 토큰 i 의 하위 나무 다음 토큰.
            int skip(int i) const {
                int pending = 1;
                while (pending > 0) { pending += tok[i].size - 1; ++i; }
                return i;
            }
            String raw(int i) const { return String(js + tok[i].start, size_t(tok[i].end - tok[i].start)); }
            /// JSON 문자열 토큰의 내용(이스케이프 풀기).
            String str(int i) const {
                String r;
                for (ptrdiff_t p = tok[i].start; p < tok[i].end; ++p) {
                    const char c = js[p];
                    if (c != '\\' || p + 1 >= tok[i].end) { r += c; continue; }
                    const char e = js[++p];
                    if (e == 'n') { r += '\n'; }
                    else if (e == 't') { r += '\t'; }
                    else if (e == 'r') { r += '\r'; }
                    else if (e == 'b') { r += '\b'; }
                    else if (e == 'f') { r += '\f'; }
                    else if (e == 'u' && p + 4 < tok[i].end) {
                        unsigned cp = unsigned(std::strtoul(String(js + p + 1, 4).cStr(), nullptr, 16));
                        p += 4;
                        if (cp >= 0xD800 && cp < 0xDC00 && p + 6 < tok[i].end && js[p + 1] == '\\' && js[p + 2] == 'u') {
                            const unsigned lo = unsigned(std::strtoul(String(js + p + 3, 4).cStr(), nullptr, 16));
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            p += 6;
                        }
                        if (cp < 0x80) { r += char(cp); }
                        else if (cp < 0x800) { r += char(0xC0 | (cp >> 6)); r += char(0x80 | (cp & 0x3F)); }
                        else if (cp < 0x10000) { r += char(0xE0 | (cp >> 12)); r += char(0x80 | ((cp >> 6) & 0x3F)); r += char(0x80 | (cp & 0x3F)); }
                        else { r += char(0xF0 | (cp >> 18)); r += char(0x80 | ((cp >> 12) & 0x3F)); r += char(0x80 | ((cp >> 6) & 0x3F)); r += char(0x80 | (cp & 0x3F)); }
                    }
                    else { r += e; }
                }
                return r;
            }
            bool isNumber(int i) const {
                if (tok[i].type != JSMN_PRIMITIVE) { return false; }
                const char c = js[tok[i].start];
                return c == '-' || (c >= '0' && c <= '9');
            }
            float num(int i) const { return std::strtof(raw(i).cStr(), nullptr); }
            /// 객체 i 의 키 name 의 값 토큰(없으면 -1).
            int find(int i, const char* name) const {
                if (tok[i].type != JSMN_OBJECT) { return -1; }
                int k = i + 1;
                for (int n = 0; n < tok[i].size; ++n) {
                    if (str(k) == name) { return k + 1; }
                    k = skip(k + 1);
                }
                return -1;
            }

            /// 객체 i 를 prefix 아래로 펼칩니다.
            void walk(int i, const String& prefix) {
                int k = i + 1;
                for (int n = 0; n < tok[i].size; ++n) {
                    const String name = str(k);
                    const int v = k + 1;
                    k = skip(v);
                    if (name == "pbrMetallicRoughness" && prefix.empty() && tok[v].type == JSMN_OBJECT) { walk(v, prefix); }
                    else if (name == "extensions" && tok[v].type == JSMN_OBJECT) {
                        int e = v + 1;
                        for (int m = 0; m < tok[v].size; ++m) {
                            const String ext = str(e);
                            if (tok[e + 1].type == JSMN_OBJECT) { walk(e + 1, prefix + ext + "."); }
                            e = skip(e + 1);
                        }
                    }
                    else if (name == "extras") { Property p; p.key = prefix + "extras"; p.type = uint32_t(MaterialValueType::STRING); p.s = raw(v); out->pushBack(std::move(p)); }
                    else if (tok[v].type == JSMN_OBJECT && find(v, "index") >= 0 && isNumber(find(v, "index"))) { textureInfo(v, prefix + name); }
                    else if (tok[v].type == JSMN_OBJECT) { walk(v, prefix + name + "."); }
                    else { value(v, prefix + name); }
                }
            }

            /// 숫자·불·문자열·숫자 배열(1~4) 하나.
            void value(int v, const String& key) {
                Property p;
                p.key = key.clone();
                if (tok[v].type == JSMN_STRING) { p.type = uint32_t(MaterialValueType::STRING); p.s = str(v); out->pushBack(std::move(p)); return; }
                if (tok[v].type == JSMN_PRIMITIVE) {
                    const char c = js[tok[v].start];
                    if (c == 't' || c == 'f') { p.type = uint32_t(MaterialValueType::BOOL); p.i = c == 't' ? 1 : 0; out->pushBack(std::move(p)); return; }
                    if (c == 'n') { return; }
                    p.type = uint32_t(MaterialValueType::FLOAT); p.f[0] = num(v); out->pushBack(std::move(p)); return;
                }
                if (tok[v].type == JSMN_ARRAY && tok[v].size >= 1 && tok[v].size <= 4) {
                    bool numbers = true;
                    for (int m = 0; m < tok[v].size; ++m) { numbers = numbers && isNumber(v + 1 + m); }
                    if (numbers) {
                        for (int m = 0; m < tok[v].size; ++m) { p.f[m] = num(v + 1 + m); }
                        p.type = uint32_t(MaterialValueType::FLOAT) + uint32_t(tok[v].size - 1);
                        out->pushBack(std::move(p));
                        return;
                    }
                }
                warnings->pushBack("담지 않은 값(숫자 1~4 개 배열이 아님): " + key);
            }

            /// 텍스처 정보 객체(index·texCoord·KHR_texture_transform + 그 밖 값은 <키>.<이름>).
            void textureInfo(int v, const String& key) {
                Property p;
                p.key = key.clone();
                p.type = uint32_t(MaterialValueType::TEXTURE);
                const int index = int(num(find(v, "index")));
                if (index < 0 || size_t(index) >= data->textures_count) { warnings->pushBack("텍스처 번호가 범위 밖: " + key); return; }
                const cgltf_texture& t = data->textures[index];
                const cgltf_image* img = (textureExtensions && t.has_basisu && t.basisu_image) ? t.basisu_image
                    : (t.image ? t.image : (t.has_basisu ? t.basisu_image : (t.has_webp ? t.webp_image : nullptr)));
                p.tex.image = img ? int(img - data->images) : -1;
                if (t.sampler) {
                    p.tex.magFilter = uint32_t(t.sampler->mag_filter);
                    p.tex.minFilter = uint32_t(t.sampler->min_filter);
                    p.tex.wrapS = uint32_t(t.sampler->wrap_s);
                    p.tex.wrapT = uint32_t(t.sampler->wrap_t);
                }
                int k = v + 1;
                for (int n = 0; n < tok[v].size; ++n) {
                    const String name = str(k);
                    const int w = k + 1;
                    k = skip(w);
                    if (name == "index") { continue; }
                    if (name == "texCoord" && isNumber(w)) { p.tex.texCoord = uint32_t(num(w)); continue; }
                    if (name == "extensions" && tok[w].type == JSMN_OBJECT) {
                        int e = w + 1;
                        for (int m = 0; m < tok[w].size; ++m) {
                            const String ext = str(e);
                            const int o = e + 1;
                            if (ext == "KHR_texture_transform" && tok[o].type == JSMN_OBJECT) {
                                p.tex.transform = true;
                                const int off = find(o, "offset"), rot = find(o, "rotation"), sc = find(o, "scale"), tc = find(o, "texCoord");
                                if (off >= 0 && tok[off].type == JSMN_ARRAY && tok[off].size == 2) { p.tex.offset[0] = num(off + 1); p.tex.offset[1] = num(off + 2); }
                                if (rot >= 0 && isNumber(rot)) { p.tex.rotation = num(rot); }
                                if (sc >= 0 && tok[sc].type == JSMN_ARRAY && tok[sc].size == 2) { p.tex.scale[0] = num(sc + 1); p.tex.scale[1] = num(sc + 2); }
                                if (tc >= 0 && isNumber(tc)) { p.tex.transformTexCoord = int(num(tc)); }
                            }
                            else if (tok[o].type == JSMN_OBJECT) { walk(o, key + "." + ext + "."); }
                            e = skip(o);
                        }
                        continue;
                    }
                    if (name == "extras") { Property x; x.key = key + ".extras"; x.type = uint32_t(MaterialValueType::STRING); x.s = raw(w); out->pushBack(std::move(x)); continue; }
                    if (tok[w].type == JSMN_OBJECT) { walk(w, key + "." + name + "."); continue; }
                    value(w, key + "." + name);
                }
                out->pushBack(std::move(p));
            }
        };

        /// 이름 → 산출 이름(<번호>_<ASCII 소문자 접기>).
        String outName(size_t index, const char* name) {
            String r = String::number(index);
            if (!name || !*name) { return r; }
            String s;
            for (const char* c = name; *c && s.size() < 48; ++c) {
                char ch = *c;
                if (ch >= 'A' && ch <= 'Z') { ch = char(ch - 'A' + 'a'); }
                const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-' || ch == '.';
                s += ok ? ch : '_';
            }
            return r + "_" + s;
        }

        /// glTF 의 열·행렬(열 우선 16) → 이동·회전(쿼터니언)·크기. glTF 는 기울임 없는 TRS 만 허용합니다.
        void decompose(const float* m, float* t, float* q, float* s) {
            t[0] = m[12]; t[1] = m[13]; t[2] = m[14];
            float c[3][3];
            for (int j = 0; j < 3; ++j) {
                s[j] = std::sqrt(m[j * 4 + 0] * m[j * 4 + 0] + m[j * 4 + 1] * m[j * 4 + 1] + m[j * 4 + 2] * m[j * 4 + 2]);
            }
            const float det = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[4] * (m[1] * m[10] - m[2] * m[9]) + m[8] * (m[1] * m[6] - m[2] * m[5]);
            if (det < 0) { s[0] = -s[0]; }
            for (int j = 0; j < 3; ++j) { for (int r = 0; r < 3; ++r) { c[j][r] = s[j] != 0 ? m[j * 4 + r] / s[j] : (r == j ? 1.0f : 0.0f); } }
            // 열 c[j] 가 회전 행렬의 열. R(r, j) = c[j][r].
            const float tr = c[0][0] + c[1][1] + c[2][2];
            if (tr > 0) {
                const float k = std::sqrt(tr + 1.0f) * 2.0f;
                q[3] = 0.25f * k; q[0] = (c[1][2] - c[2][1]) / k; q[1] = (c[2][0] - c[0][2]) / k; q[2] = (c[0][1] - c[1][0]) / k;
            }
            else if (c[0][0] > c[1][1] && c[0][0] > c[2][2]) {
                const float k = std::sqrt(1.0f + c[0][0] - c[1][1] - c[2][2]) * 2.0f;
                q[3] = (c[1][2] - c[2][1]) / k; q[0] = 0.25f * k; q[1] = (c[1][0] + c[0][1]) / k; q[2] = (c[2][0] + c[0][2]) / k;
            }
            else if (c[1][1] > c[2][2]) {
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
            String name;
            Array<Instance> instances;
            /// 골격 노드가 쓰는 메시(spec-58 AN4): 정점 꼴 뒤에 JOINTS0·WEIGHTS0 를 붙여 구움(기술 꼴에 없으면).
            bool skinned = false;
        };

        /// cgltf 의 파일 걸이 → 앱 읽기 콜백. 바깥 버퍼(glTF 파일 기준 상대 경로, cgltf 가 퍼센트를 풂)만 이 길로 옵니다.
        struct ReadContext {
            GltfReadFile read;
            void* user;
        };
        cgltf_result readBuffer(const cgltf_memory_options*, const cgltf_file_options* file, const char* path, cgltf_size* size, void** data) {
            const ReadContext* c = (const ReadContext*)file->user_data;
            Array<uint8_t> bytes;
            if (!c->read || !c->read(c->user, StringView(path, std::strlen(path)), &bytes)) { return cgltf_result_file_not_found; }
            // 버퍼 길이가 주어지면 그만큼만(cgltf 기본 읽기와 같음).
            const size_t want = size && *size ? size_t(*size) : bytes.size();
            if (bytes.size() < want) { return cgltf_result_io_error; }
            void* p = std::malloc(want ? want : 1);
            if (!p) { return cgltf_result_out_of_memory; }
            if (want) { std::memcpy(p, bytes.data(), want); }
            if (size) { *size = want; }
            *data = p;
            return cgltf_result_success;
        }
        void releaseBuffer(const cgltf_memory_options*, const cgltf_file_options*, void* data) { std::free(data); }
    }

    bool bakeGltf(const uint8_t* bytes, size_t size, const GltfBakeOptions& args, GltfBakeResult* out) {
        out->textures.clear();
        out->files.clear();
        out->warnings.clear();
        out->error.clear();
        if (!args.profile) { out->error = "기술(profile)이 없습니다"; return false; }
        const GltfBakeProfile& prof = *args.profile;
        const Map<String, bool>& textureKeys = prof.textures;
        const Set<String>& valueKeys = prof.values;
        const Set<String>& alphaModes = prof.alpha;
        const bool doubleSided = prof.doubleSided;
        const Array<GltfVertexElement>& profile = prof.vertex;
        bool needNormal = false, needTangent = false, hasPosition = false;
        for (const GltfVertexElement& v : profile) {
            if (v.semantic == uint32_t(VertexSemantic::NORMAL)) { needNormal = true; }
            if (v.semantic == uint32_t(VertexSemantic::TANGENT)) { needTangent = true; needNormal = true; }
            if (v.semantic == uint32_t(VertexSemantic::POSITION)) {
                hasPosition = true;
                if (!(v.type == VT_F32 && v.components == 3)) { out->error = "POSITION 은 F32x3 만 받습니다"; return false; }
            }
        }
        if (!hasPosition) { out->error = "정점 꼴에 POSITION 이 없습니다"; return false; }
        const String path = String(args.path.data(), args.path.size());
        const String stem = String(args.name.data(), args.name.size());

        // ---- glTF
        cgltf_options options{};
        ReadContext readContext{ args.read, args.readUser };
        options.file.read = readBuffer;
        options.file.release = releaseBuffer;
        options.file.user_data = &readContext;
        cgltf_data* data = nullptr;
        if (cgltf_parse(&options, bytes, size, &data) != cgltf_result_success) { out->error = "glTF 를 읽을 수 없습니다"; return false; }
        struct Free { cgltf_data* d; ~Free() { cgltf_free(d); } } freeData{ data };
        // 기준 경로 "" → 바깥 버퍼 경로는 URI 그대로(읽기 콜백이 glTF 파일 기준으로 풂).
        if (cgltf_load_buffers(&options, data, "") != cgltf_result_success) { out->error = "버퍼를 읽을 수 없습니다"; return false; }
        if (cgltf_validate(data) != cgltf_result_success) { out->error = "glTF 검사 실패"; return false; }
        for (size_t i = 0; i < data->extensions_required_count; ++i) {
            const String e = data->extensions_required[i];
            const bool imageExt = args.textureExtensions && (e == "KHR_texture_basisu" || e == "EXT_texture_webp");
            if (e != "KHR_texture_transform" && e != "KHR_materials_emissive_strength" && e != "KHR_mesh_quantization" && !imageExt) {
                out->error = "받지 않는 필수 확장: " + e;
                return false;
            }
        }
        Array<String>& warnings = out->warnings;

        // ---- 머티리얼: JSON 을 걸어 속성 표로
        Array<jsmntok_t> tokens;
        {
            jsmn_parser parser; jsmn_init(&parser);
            const int count = jsmn_parse(&parser, data->json, data->json_size, nullptr, 0);
            if (count <= 0) { out->error = "JSON 토큰을 셀 수 없습니다"; return false; }
            tokens.resize(size_t(count));
            jsmn_init(&parser);
            if (jsmn_parse(&parser, data->json, data->json_size, tokens.data(), tokens.size()) != count) { out->error = "JSON 읽기 실패"; return false; }
        }
        MaterialWalker walker;
        walker.js = data->json; walker.tok = tokens.data(); walker.data = data; walker.warnings = &warnings;
        walker.textureExtensions = args.textureExtensions;
        const int materialsTok = walker.find(0, "materials");
        Array<String> materialPaths(data->materials_count);
        Map<Pair<int, bool>, String> texturePaths;   // (이미지, sRGB) → 가상 경로
        bool needDefaultMaterial = false;
        for (size_t mi = 0; mi < data->meshes_count; ++mi) {
            for (size_t pi = 0; pi < data->meshes[mi].primitives_count; ++pi) { if (!data->meshes[mi].primitives[pi].material) { needDefaultMaterial = true; } }
        }
        Array<Array<Property>> materialProps(data->materials_count);
        if (materialsTok >= 0) {
            if (tokens[size_t(materialsTok)].type != JSMN_ARRAY || size_t(tokens[size_t(materialsTok)].size) != data->materials_count) {
                out->error = "materials 배열이 cgltf 와 다릅니다"; return false;
            }
            int k = materialsTok + 1;
            for (size_t i = 0; i < data->materials_count; ++i) {
                walker.out = &materialProps[i];
                if (tokens[size_t(k)].type == JSMN_OBJECT) { walker.walk(k, ""); }
                k = walker.skip(k);
            }
        }
        for (size_t i = 0; i < data->materials_count; ++i) {
            const String name = outName(i, data->materials[i].name);
            materialPaths[i] = path + "/materials/" + name;
            Array<Property>& props = materialProps[i];
            yr::sort(props.begin(), props.end(), [](const Property& a, const Property& b) { return a.key < b.key; });
            for (size_t j = 1; j < props.size(); ++j) {
                if (props[j].key == props[j - 1].key) { out->error = "머티리얼 " + name + " 에 같은 키가 둘: " + props[j].key; return false; }
            }
            for (const Property& p : props) {
                if (p.type == uint32_t(MaterialValueType::TEXTURE)) {
                    const auto t = textureKeys.locate(p.key);
                    if (t != textureKeys.end() && p.tex.image >= 0) { texturePaths.tryEmplace(Pair<int, bool>{ p.tex.image, t->second }); }
                    else if (t == textureKeys.end()) { warnings.pushBack("머티리얼 " + name + ": 기술이 쓰지 않는 텍스처라 굽지 않음: " + p.key); }
                    else { warnings.pushBack("머티리얼 " + name + ": 이미지가 없는 텍스처: " + p.key); }
                }
                else if (p.key == "alphaMode" && !alphaModes.contains(p.s)) { warnings.pushBack("머티리얼 " + name + ": 기술이 받지 않는 알파 꼴 " + p.s); }
                else if (p.key == "doubleSided" && p.i && !doubleSided) { warnings.pushBack("머티리얼 " + name + ": 기술이 양면을 받지 않음"); }
                else if (p.type != uint32_t(MaterialValueType::STRING) && !valueKeys.contains(p.key)) { warnings.pushBack("머티리얼 " + name + ": 기술이 쓰지 않는 값(표에는 담음): " + p.key); }
            }
        }

        // ---- 텍스처 목록(원본 바이트 또는 바깥 URI — 굽기는 부른 쪽)
        for (auto& t : texturePaths) {
            const int ii = t.first.first;
            const bool srgb = t.first.second;
            const cgltf_image& img = data->images[ii];
            GltfBakeTexture tex;
            tex.image = ii;
            tex.srgb = srgb;
            tex.name = outName(size_t(ii), img.name) + (srgb ? "_srgb" : "_linear");
            t.second = path + "/textures/" + tex.name;
            tex.path = t.second.clone();
            tex.extension = ".png";
            if (img.mime_type && std::strcmp(img.mime_type, "image/jpeg") == 0) { tex.extension = ".jpg"; }
            if (img.mime_type && std::strcmp(img.mime_type, "image/ktx2") == 0) { tex.extension = ".ktx2"; }
            if (img.mime_type && std::strcmp(img.mime_type, "image/webp") == 0) { tex.extension = ".webp"; }
            if (img.uri && std::strncmp(img.uri, "data:", 5) != 0) {
                String u = img.uri; cgltf_decode_uri(&u[0]); u.resize(std::strlen(u.cStr()));
                tex.uri = std::move(u);
            }
            else if (img.uri) {
                const char* comma = std::strstr(img.uri, ";base64,");
                if (!comma) { out->error = "base64 가 아닌 data URI 이미지 " + String::number(size_t(ii)); return false; }
                if (std::strncmp(img.uri, "data:image/jpeg", 15) == 0) { tex.extension = ".jpg"; }
                if (std::strncmp(img.uri, "data:image/ktx2", 15) == 0) { tex.extension = ".ktx2"; }
                if (std::strncmp(img.uri, "data:image/webp", 15) == 0) { tex.extension = ".webp"; }
                const char* b64 = comma + 8;
                const size_t len = std::strlen(b64);
                size_t bsize = len / 4 * 3;
                if (len >= 1 && b64[len - 1] == '=') { --bsize; }
                if (len >= 2 && b64[len - 2] == '=') { --bsize; }
                void* decoded = nullptr;
                if (cgltf_load_buffer_base64(&options, bsize, b64, &decoded) != cgltf_result_success) { out->error = "이미지 " + String::number(size_t(ii)) + " base64 풀기 실패"; return false; }
                tex.bytes.assign((const uint8_t*)decoded, bsize);
                std::free(decoded);
            }
            else if (img.buffer_view && img.buffer_view->buffer->data) {
                const uint8_t* p = (const uint8_t*)img.buffer_view->buffer->data + img.buffer_view->offset;
                tex.bytes.assign(p, img.buffer_view->size);
            }
            else { out->error = "이미지 " + String::number(size_t(ii)) + " 의 자료가 없습니다"; return false; }
            out->textures.pushBack(std::move(tex));
        }

        // ---- 머티리얼 쓰기
        auto writeMaterial = [&](const Array<Property>& props, const String& name, const String& vpath) {
            ByteWriter w;
            StringPool strings;
            Array<MaterialFileProperty> fileProps;
            Array<MaterialFileTexture> fileTex;
            for (const Property& p : props) {
                MaterialFileProperty fp{};
                strings.add(p.key, &fp.keyOffset, &fp.keyLength);
                fp.type = p.type;
                if (p.type <= uint32_t(MaterialValueType::VEC4)) { std::memcpy(fp.value, p.f, sizeof(fp.value)); }
                else if (p.type == uint32_t(MaterialValueType::INT) || p.type == uint32_t(MaterialValueType::BOOL)) { fp.value[0] = uint32_t(p.i); }
                else if (p.type == uint32_t(MaterialValueType::STRING)) { strings.add(p.s, &fp.value[0], &fp.value[1]); }
                else if (p.type == uint32_t(MaterialValueType::TEXTURE)) {
                    MaterialFileTexture t{};
                    const auto key = textureKeys.locate(p.key);
                    if (key != textureKeys.end() && p.tex.image >= 0) {
                        const String& vp = *texturePaths.find(Pair<int, bool>{ p.tex.image, key->second });
                        strings.add(vp, &t.pathOffset, &t.pathLength);
                        t.flags |= MATERIAL_TEXTURE_BAKED | (key->second ? MATERIAL_TEXTURE_SRGB : 0u);
                    }
                    else { t.pathOffset = uint32_t(strings.chars.size()); }
                    String source = "image " + String::number(p.tex.image);
                    if (p.tex.image >= 0) {
                        const cgltf_image& img = data->images[p.tex.image];
                        if (img.uri && std::strncmp(img.uri, "data:", 5) != 0) { source = img.uri; }
                        else if (img.name && *img.name) { source = img.name; }
                    }
                    strings.add(source, &t.sourceOffset, &t.sourceLength);
                    t.texCoord = p.tex.texCoord;
                    t.magFilter = p.tex.magFilter; t.minFilter = p.tex.minFilter;
                    t.wrapS = p.tex.wrapS ? p.tex.wrapS : uint32_t(MATERIAL_WRAP_REPEAT);
                    t.wrapT = p.tex.wrapT ? p.tex.wrapT : uint32_t(MATERIAL_WRAP_REPEAT);
                    if (p.tex.transform) { t.flags |= MATERIAL_TEXTURE_TRANSFORM; }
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
            GltfBakeFile f;
            f.kind = GltfBakeKind::MATERIAL;
            f.path = vpath.clone();
            f.file = "materials/" + name + ".yrmat";
            f.bytes = std::move(w.bytes);
            out->files.pushBack(std::move(f));
        };
        for (size_t i = 0; i < data->materials_count; ++i) {
            writeMaterial(materialProps[i], outName(i, data->materials[i].name), materialPaths[i]);
        }
        const String defaultMaterialPath = path + "/materials/default";
        if (needDefaultMaterial) { writeMaterial({}, "default", defaultMaterialPath); }

        // ---- 산출 메시 목록
        Array<OutMesh> outMeshes;
        Array<const cgltf_node*> sceneRoots;
        {
            const cgltf_scene* scene = data->scene ? data->scene : (data->scenes_count ? &data->scenes[0] : nullptr);
            if (scene) { for (size_t i = 0; i < scene->nodes_count; ++i) { sceneRoots.pushBack(scene->nodes[i]); } }
            else { for (size_t i = 0; i < data->nodes_count; ++i) { if (!data->nodes[i].parent) { sceneRoots.pushBack(&data->nodes[i]); } } }
        }
        if (args.flatten) {
            OutMesh m;
            m.name = stem.clone();
            Array<const cgltf_node*> stack;
            for (size_t i = sceneRoots.size(); i-- > 0;) { stack.pushBack(sceneRoots[i]); }
            while (!stack.empty()) {
                const cgltf_node* n = stack.back(); stack.popBack();
                if (n->mesh) {
                    for (size_t p = 0; p < n->mesh->primitives_count; ++p) {
                        Instance inst;
                        inst.prim = &n->mesh->primitives[p];
                        inst.hasMatrix = true;
                        cgltf_node_transform_world(n, inst.matrix);
                        m.instances.pushBack(inst);
                    }
                }
                for (size_t c = n->children_count; c-- > 0;) { stack.pushBack(n->children[c]); }
            }
            outMeshes.pushBack(std::move(m));
        }
        else {
            for (size_t i = 0; i < data->meshes_count; ++i) {
                OutMesh m;
                m.name = outName(i, data->meshes[i].name);
                for (size_t p = 0; p < data->meshes[i].primitives_count; ++p) { Instance inst; inst.prim = &data->meshes[i].primitives[p]; m.instances.pushBack(inst); }
                for (size_t n = 0; n < data->nodes_count; ++n) { m.skinned = m.skinned || (data->nodes[n].skin && data->nodes[n].mesh == &data->meshes[i]); }
                outMeshes.pushBack(std::move(m));
            }
        }

        // ---- 메시 굽기
        Array<Array<String>> meshSlots(outMeshes.size());   // 메시마다 칸 → 머티리얼 경로
        Array<String> meshPaths(outMeshes.size());
        Array<MeshBounds> meshBounds(outMeshes.size());
        Array<Array<float>> jointBoxes(outMeshes.size());   // 스킨 메시마다 관절 번호 → 그 관절이 움직이는 정점들의 AABB(min 3·max 3, 비었으면 min > max)
        for (size_t om = 0; om < outMeshes.size(); ++om) {
            const OutMesh& mesh = outMeshes[om];
            Array<GltfBakeVertex> vtx;
            Array<uint32_t> idx;
            Array<GltfBakePart> parts;
            Array<const cgltf_material*> slotMaterials;
            for (const Instance& inst : mesh.instances) {
                const cgltf_primitive& prim = *inst.prim;
                if (prim.type != cgltf_primitive_type_triangles && prim.type != cgltf_primitive_type_triangle_strip && prim.type != cgltf_primitive_type_triangle_fan) {
                    out->error = "메시 " + mesh.name + ": 삼각형이 아닌 primitive(점·선)는 받지 않습니다";
                    return false;
                }
                if (prim.has_draco_mesh_compression) { out->error = "Draco 압축은 받지 않습니다"; return false; }
                const cgltf_accessor* acc[8] = {};
                for (size_t a = 0; a < prim.attributes_count; ++a) {
                    const cgltf_attribute& at = prim.attributes[a];
                    if (at.type == cgltf_attribute_type_position && at.index == 0) { acc[0] = at.data; }
                    else if (at.type == cgltf_attribute_type_normal && at.index == 0) { acc[1] = at.data; }
                    else if (at.type == cgltf_attribute_type_tangent && at.index == 0) { acc[2] = at.data; }
                    else if (at.type == cgltf_attribute_type_texcoord && at.index == 0) { acc[3] = at.data; }
                    else if (at.type == cgltf_attribute_type_texcoord && at.index == 1) { acc[4] = at.data; }
                    else if (at.type == cgltf_attribute_type_color && at.index == 0) { acc[5] = at.data; }
                    else if (at.type == cgltf_attribute_type_joints && at.index == 0) { acc[6] = at.data; }
                    else if (at.type == cgltf_attribute_type_weights && at.index == 0) { acc[7] = at.data; }
                }
                if (!acc[0]) { out->error = "메시 " + mesh.name + ": POSITION 이 없는 primitive"; return false; }
                const size_t count = acc[0]->count;
                Array<GltfBakeVertex> pv(count);
                for (GltfBakeVertex& v : pv) {
                    std::memset(&v, 0, sizeof(v));
                    v.col[0] = v.col[1] = v.col[2] = v.col[3] = 1.0f;
                }
                const size_t comps[8] = { 3, 3, 4, 2, 2, 4, 4, 4 };
                for (int a = 0; a < 8; ++a) {
                    if (!acc[a]) { continue; }
                    if (acc[a]->count != count) { out->error = "메시 " + mesh.name + ": 속성 개수가 POSITION 과 다릅니다"; return false; }
                    const size_t n = cgltf_num_components(acc[a]->type);
                    Array<float> f(count * n);
                    if (cgltf_accessor_unpack_floats(acc[a], f.data(), f.size()) != f.size()) { out->error = "메시 " + mesh.name + ": 접근자 풀기 실패"; return false; }
                    for (size_t i = 0; i < count; ++i) {
                        float* dst = a == 0 ? pv[i].pos : a == 1 ? pv[i].nrm : a == 2 ? pv[i].tan : a == 3 ? pv[i].uv0 : a == 4 ? pv[i].uv1 : a == 5 ? pv[i].col : a == 6 ? pv[i].jnt : pv[i].wgt;
                        for (size_t c = 0; c < yr::min(n, comps[a]); ++c) { dst[c] = f[i * n + c]; }
                    }
                }
                // 인덱스(없으면 차례), strip·fan 은 목록으로
                Array<uint32_t> src;
                const size_t ic = prim.indices ? prim.indices->count : count;
                src.resize(ic);
                for (size_t i = 0; i < ic; ++i) { src[i] = prim.indices ? uint32_t(cgltf_accessor_read_index(prim.indices, i)) : uint32_t(i); }
                Array<uint32_t> pi;
                if (prim.type == cgltf_primitive_type_triangles) { pi = std::move(src); pi.resize(pi.size() / 3 * 3); }
                else if (prim.type == cgltf_primitive_type_triangle_strip) {
                    for (size_t i = 0; i + 2 < src.size(); ++i) {
                        if (i % 2 == 0) { pi.pushBack(src[i]); pi.pushBack(src[i + 1]); pi.pushBack(src[i + 2]); }
                        else { pi.pushBack(src[i + 1]); pi.pushBack(src[i]); pi.pushBack(src[i + 2]); }
                    }
                }
                else {
                    for (size_t i = 1; i + 1 < src.size(); ++i) { pi.pushBack(src[i]); pi.pushBack(src[i + 1]); pi.pushBack(src[0]); }
                }
                for (uint32_t i : pi) { if (i >= count) { out->error = "메시 " + mesh.name + ": 인덱스가 정점 밖"; return false; } }
                // 없는 법선·접선: 모서리로 풀어 만들고 다시 잇기
                const bool makeNormal = needNormal && !acc[1];
                int tangentUv = 0;
                if (prim.material && prim.material->normal_texture.texture) { tangentUv = prim.material->normal_texture.texcoord == 1 ? 1 : 0; }
                const bool makeTangent = needTangent && !acc[2] && acc[tangentUv == 1 ? 4 : 3] != nullptr;
                if (makeNormal || makeTangent) {
                    Array<GltfBakeVertex> corners(pi.size());
                    for (size_t i = 0; i < pi.size(); ++i) { corners[i] = pv[pi[i]]; }
                    if (makeNormal) {
                        for (size_t t = 0; t + 2 < corners.size(); t += 3) {
                            const float* p0 = corners[t].pos; const float* p1 = corners[t + 1].pos; const float* p2 = corners[t + 2].pos;
                            const float e1[3] = { p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2] }, e2[3] = { p2[0] - p0[0], p2[1] - p0[1], p2[2] - p0[2] };
                            float n[3] = { e1[1] * e2[2] - e1[2] * e2[1], e1[2] * e2[0] - e1[0] * e2[2], e1[0] * e2[1] - e1[1] * e2[0] };
                            const float l = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                            if (l > 0) { n[0] /= l; n[1] /= l; n[2] /= l; }
                            for (int c = 0; c < 3; ++c) { std::memcpy(corners[t + c].nrm, n, sizeof(n)); }
                        }
                    }
                    if (makeTangent) {
                        MikkCorners mc{ &corners, tangentUv };
                        SMikkTSpaceInterface mi{};
                        mi.m_getNumFaces = [](const SMikkTSpaceContext* c) { return int(((MikkCorners*)c->m_pUserData)->corners->size() / 3); };
                        mi.m_getNumVerticesOfFace = [](const SMikkTSpaceContext*, const int) { return 3; };
                        mi.m_getPosition = [](const SMikkTSpaceContext* c, float o[], const int f, const int v) {
                            std::memcpy(o, (*((MikkCorners*)c->m_pUserData)->corners)[size_t(f) * 3 + size_t(v)].pos, 12);
                        };
                        mi.m_getNormal = [](const SMikkTSpaceContext* c, float o[], const int f, const int v) {
                            std::memcpy(o, (*((MikkCorners*)c->m_pUserData)->corners)[size_t(f) * 3 + size_t(v)].nrm, 12);
                        };
                        mi.m_getTexCoord = [](const SMikkTSpaceContext* c, float o[], const int f, const int v) {
                            const MikkCorners* m = (const MikkCorners*)c->m_pUserData;
                            const GltfBakeVertex& x = (*m->corners)[size_t(f) * 3 + size_t(v)];
                            // MikkTSpace 는 v 가 위(OpenGL), glTF 는 v 가 아래라 v 를 뒤집어 줍니다(그러지 않으면 종법선 부호가 반대).
                            const float* uv = m->uvSet == 1 ? x.uv1 : x.uv0;
                            o[0] = uv[0];
                            o[1] = 1.0f - uv[1];
                        };
                        mi.m_setTSpaceBasic = [](const SMikkTSpaceContext* c, const float t[], const float sign, const int f, const int v) {
                            GltfBakeVertex& x = (*((MikkCorners*)c->m_pUserData)->corners)[size_t(f) * 3 + size_t(v)];
                            x.tan[0] = t[0]; x.tan[1] = t[1]; x.tan[2] = t[2]; x.tan[3] = sign;
                        };
                        SMikkTSpaceContext ctx{ &mi, &mc };
                        if (!genTangSpaceDefault(&ctx)) { out->error = "메시 " + mesh.name + ": MikkTSpace 실패"; return false; }
                    }
                    Array<uint32_t> remap(corners.size());
                    const size_t unique = meshopt_generateVertexRemap(remap.data(), nullptr, corners.size(), corners.data(), corners.size(), sizeof(GltfBakeVertex));
                    pv.resize(unique);
                    meshopt_remapVertexBuffer(pv.data(), corners.data(), corners.size(), sizeof(GltfBakeVertex), remap.data());
                    pi.assign(remap.data(), remap.size());
                }
                // 평탄화: 세계 변환(glTF 좌표에서)
                if (inst.hasMatrix) {
                    const float* m = inst.matrix;
                    const float det = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[4] * (m[1] * m[10] - m[2] * m[9]) + m[8] * (m[1] * m[6] - m[2] * m[5]);
                    // 법선 행렬 = 역전치 3×3 의 수반(크기는 정규화로 지움).
                    const float a = m[0], b = m[4], c = m[8], d = m[1], e = m[5], f = m[9], g = m[2], h = m[6], k = m[10];
                    const float nm[9] = { e * k - f * h, f * g - d * k, d * h - e * g, c * h - b * k, a * k - c * g, b * g - a * h, b * f - c * e, c * d - a * f, a * e - b * d };
                    for (GltfBakeVertex& v : pv) {
                        const float p[3] = { v.pos[0], v.pos[1], v.pos[2] };
                        for (int r = 0; r < 3; ++r) { v.pos[r] = m[r] * p[0] + m[4 + r] * p[1] + m[8 + r] * p[2] + m[12 + r]; }
                        const float n[3] = { v.nrm[0], v.nrm[1], v.nrm[2] };
                        for (int r = 0; r < 3; ++r) { v.nrm[r] = nm[r * 3] * n[0] + nm[r * 3 + 1] * n[1] + nm[r * 3 + 2] * n[2]; }
                        if (det < 0) { for (int r = 0; r < 3; ++r) { v.nrm[r] = -v.nrm[r]; } }
                        const float t[3] = { v.tan[0], v.tan[1], v.tan[2] };
                        for (int r = 0; r < 3; ++r) { v.tan[r] = m[r] * t[0] + m[4 + r] * t[1] + m[8 + r] * t[2]; }
                        float ln = std::sqrt(v.nrm[0] * v.nrm[0] + v.nrm[1] * v.nrm[1] + v.nrm[2] * v.nrm[2]);
                        if (ln > 0) { for (int r = 0; r < 3; ++r) { v.nrm[r] /= ln; } }
                        float lt = std::sqrt(v.tan[0] * v.tan[0] + v.tan[1] * v.tan[1] + v.tan[2] * v.tan[2]);
                        if (lt > 0) { for (int r = 0; r < 3; ++r) { v.tan[r] /= lt; } }
                        if (det < 0) { v.tan[3] = -v.tan[3]; }
                    }
                    if (det < 0) { for (size_t t = 0; t + 2 < pi.size(); t += 3) { std::swap(pi[t + 1], pi[t + 2]); } }
                }
                // Z 뒤집기 + 배율. 거울 변환은 화면에서 본 감김을 바꾸지 않으므로(glTF 반시계 앞면이 그대로 반시계), 엔진 앞면(시계)이
                // 되게 삼각형마다 두 꼭짓점을 맞바꿉니다(머리 주석 "좌표").
                for (GltfBakeVertex& v : pv) {
                    v.pos[2] = -v.pos[2];
                    for (int r = 0; r < 3; ++r) { v.pos[r] *= args.scale; }
                    v.nrm[2] = -v.nrm[2];
                    v.tan[2] = -v.tan[2];
                    v.tan[3] = -v.tan[3];
                }
                for (size_t t = 0; t + 2 < pi.size(); t += 3) { std::swap(pi[t + 1], pi[t + 2]); }
                // 이어 붙이기
                const uint32_t base = uint32_t(vtx.size());
                vtx.insert(vtx.end(), pv.begin(), pv.end());
                GltfBakePart part{ uint32_t(idx.size()), uint32_t(pi.size()), 0 };
                for (uint32_t i : pi) { idx.pushBack(base + i); }
                const auto found = yr::find(slotMaterials.begin(), slotMaterials.end(), prim.material);
                part.slot = uint32_t(found - slotMaterials.begin());
                if (found == slotMaterials.end()) { slotMaterials.pushBack(prim.material); }
                parts.pushBack(part);
            }
            if (parts.empty()) { warnings.pushBack("메시 " + mesh.name + ": primitive 가 없어 내지 않음"); continue; }
            if (vtx.empty() || idx.empty()) { out->error = "메시 " + mesh.name + ": 삼각형이 없습니다"; return false; }

            // ---- 걸이(도구: 순서 최적화·LOD)
            const uint32_t partCount = uint32_t(parts.size());
            Array<GltfBakePart> lodParts(parts.clone());          // 단계 × 부분
            Array<float> lodErrors(1, 0.0f);
            if (args.meshHook && !args.meshHook(args.hookUser, mesh.name, &vtx, &idx, parts, &lodParts, &lodErrors, &out->error)) { return false; }
            const uint32_t lods = uint32_t(lodErrors.size());
            if (lodParts.size() != size_t(lods) * partCount) { out->error = "메시 " + mesh.name + ": 걸이가 낸 LOD 부분 수가 맞지 않습니다"; return false; }

            // ---- 정점 꼴. 스킨 메시는 기술 꼴 뒤에 JOINTS0(U16x4)·WEIGHTS0(정규화 U16x4) — 기술 꼴에 이미 있으면 그대로(spec-58 AN4:
            // 앞부분이 기술 꼴 그대로라 스키닝 컴퓨트가 그 부분만 스킨해 기술 꼴 메시에 씀, 대체 길은 이 꼴 그대로 그림).
            Array<GltfVertexElement> layout = profile.clone();
            if (mesh.skinned) {
                bool hasJoints = false, hasWeights = false;
                for (const GltfVertexElement& e : layout) {
                    hasJoints = hasJoints || e.semantic == uint32_t(VertexSemantic::JOINTS0);
                    hasWeights = hasWeights || e.semantic == uint32_t(VertexSemantic::WEIGHTS0);
                }
                if (!hasJoints) { layout.pushBack(GltfVertexElement{ uint32_t(VertexSemantic::JOINTS0), VT_U16, 4, false }); }
                if (!hasWeights) { layout.pushBack(GltfVertexElement{ uint32_t(VertexSemantic::WEIGHTS0), VT_U16, 4, true }); }
            }
            Array<uint32_t> offsets(layout.size());
            uint32_t stride = 0;
            if (!args.cpuOnly) {
                for (GltfVertexElement& e : layout) {
                    // 부호 없는 정규화 칸에 [0, 1] 밖 값이 있으면 그 칸만 F32 로.
                    if (e.normalized && (e.type == VT_U8 || e.type == VT_U16)) {
                        bool inside = true;
                        for (const GltfBakeVertex& v : vtx) {
                            const float* s = e.semantic == 3 ? v.uv0 : e.semantic == 4 ? v.uv1 : e.semantic == 5 ? v.col : e.semantic == 7 ? v.wgt : nullptr;
                            if (!s) { continue; }
                            for (uint32_t c = 0; c < e.components; ++c) { inside = inside && s[c] >= 0.0f && s[c] <= 1.0f; }
                        }
                        if (!inside) {
                            warnings.pushBack("메시 " + mesh.name + ": 정규화 칸이 [0, 1] 밖이라 F32 로 남김(의미 " + String::number(e.semantic) + ")");
                            e.type = VT_F32; e.normalized = false;
                        }
                    }
                }
                for (size_t i = 0; i < layout.size(); ++i) {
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
                for (uint32_t i = first; i < first + count; ++i) { b.add(vtx[idx[i]].pos); }
                float r2 = 0;
                for (uint32_t i = first; i < first + count; ++i) { b.radius(vtx[idx[i]].pos, &r2); }
                return b.finish(r2);
            };
            BoundsBuilder all;
            for (const GltfBakePart& p : parts) { for (uint32_t i = p.first; i < p.first + p.count; ++i) { all.add(vtx[idx[i]].pos); } }
            float allR2 = 0;
            for (const GltfBakePart& p : parts) { for (uint32_t i = p.first; i < p.first + p.count; ++i) { all.radius(vtx[idx[i]].pos, &allR2); } }

            // ---- 쓰기
            MeshFileHeader h{};
            h.magic = MESH_FILE_MAGIC; h.version = MESH_FILE_VERSION;
            h.flags = (args.cpuOnly ? 0u : uint32_t(MESH_FILE_GPU)) | ((args.cpuOnly || args.cpuCopy) ? uint32_t(MESH_FILE_CPU_COPY) : 0u);
            h.vertexCount = vcount;
            h.vertexStride = stride;
            h.attributeCount = args.cpuOnly ? 0 : uint32_t(layout.size());
            h.positionOffset = 0;
            h.positionFormat = POSITION_FLOAT3;
            for (size_t i = 0; i < layout.size(); ++i) { if (layout[i].semantic == 0) { h.positionOffset = offsets[i]; } }
            if (args.cpuOnly) { h.positionOffset = 0; }
            h.indexCount = uint32_t(idx.size());
            h.indexSize = indexSize;
            h.partCount = partCount;
            h.lodCount = lods;
            h.materialSlotCount = uint32_t(slotMaterials.size());
            h.bounds = all.finish(allR2);
            meshBounds[om] = h.bounds;
            if (mesh.skinned) {
                Array<float>& boxes = jointBoxes[om];
                for (const GltfBakePart& p : parts) {
                    for (uint32_t i = p.first; i < p.first + p.count; ++i) {
                        const GltfBakeVertex& v = vtx[idx[i]];
                        for (int k = 0; k < 4; ++k) {
                            if (!(v.wgt[k] > 0.0f) || !(v.jnt[k] >= 0.0f && v.jnt[k] <= 65535.0f)) { continue; }
                            const size_t at = size_t(v.jnt[k]) * 6;
                            while (boxes.size() < at + 6) { for (int c = 0; c < 6; ++c) { boxes.pushBack(c < 3 ? FLT_MAX : -FLT_MAX); } }
                            for (int c = 0; c < 3; ++c) {
                                boxes[at + c] = yr::min(boxes[at + c], v.pos[c]);
                                boxes[at + 3 + c] = yr::max(boxes[at + 3 + c], v.pos[c]);
                            }
                        }
                    }
                }
            }
            ByteWriter w;
            w.put(&h, sizeof(h));
            if (!args.cpuOnly) {
                for (size_t i = 0; i < layout.size(); ++i) {
                    MeshFileAttribute a{ layout[i].semantic, layout[i].type, layout[i].components, layout[i].normalized ? 1u : 0u, offsets[i] };
                    w.put(&a, sizeof(a));
                }
            }
            for (uint32_t l = 0; l < lods; ++l) { MeshFileLod fl{ lodErrors[l], 0 }; w.put(&fl, sizeof(fl)); }
            for (uint32_t l = 0; l < lods; ++l) {
                for (uint32_t p = 0; p < partCount; ++p) {
                    const GltfBakePart& lp = lodParts[size_t(l) * partCount + p];
                    MeshFilePart fp{ lp.first, lp.count, lp.slot, 0, lp.count ? partBounds(lp.first, lp.count) : partBounds(parts[p].first, parts[p].count) };
                    w.put(&fp, sizeof(fp));
                }
            }
            if (!args.cpuOnly) {
                Array<uint8_t> vb(size_t(vcount) * stride, 0);
                for (uint32_t vi = 0; vi < vcount; ++vi) {
                    const GltfBakeVertex& v = vtx[vi];
                    for (size_t i = 0; i < layout.size(); ++i) {
                        const GltfVertexElement& e = layout[i];
                        const float* s = e.semantic == 0 ? v.pos : e.semantic == 1 ? v.nrm : e.semantic == 2 ? v.tan : e.semantic == 3 ? v.uv0 :
                                         e.semantic == 4 ? v.uv1 : e.semantic == 5 ? v.col : e.semantic == 6 ? v.jnt : v.wgt;
                        const uint32_t srcComps = e.semantic == 0 || e.semantic == 1 ? 3 : (e.semantic == 3 || e.semantic == 4) ? 2 : 4;
                        uint8_t* dst = vb.data() + size_t(vi) * stride + offsets[i];
                        for (uint32_t c = 0; c < e.components; ++c) {
                            const float x = c < srcComps ? s[c] : 0.0f;
                            if (e.type == VT_F32) { std::memcpy(dst + c * 4, &x, 4); }
                            else if (e.type == VT_I16) { const int16_t q = int16_t(e.normalized ? meshopt_quantizeSnorm(x, 16) : int(std::lround(x))); std::memcpy(dst + c * 2, &q, 2); }
                            else if (e.type == VT_U16) { const uint16_t q = uint16_t(e.normalized ? meshopt_quantizeUnorm(x, 16) : int(std::lround(x))); std::memcpy(dst + c * 2, &q, 2); }
                            else if (e.type == VT_I8) { const int8_t q = int8_t(e.normalized ? meshopt_quantizeSnorm(x, 8) : int(std::lround(x))); std::memcpy(dst + c, &q, 1); }
                            else if (e.type == VT_U8) { const uint8_t q = uint8_t(e.normalized ? meshopt_quantizeUnorm(x, 8) : int(std::lround(x))); std::memcpy(dst + c, &q, 1); }
                            else if (e.type == VT_I32) { const int32_t q = int32_t(std::lround(x)); std::memcpy(dst + c * 4, &q, 4); }
                            else if (e.type == VT_U32) { const uint32_t q = uint32_t(std::lround(x)); std::memcpy(dst + c * 4, &q, 4); }
                        }
                    }
                }
                w.put(vb.data(), vb.size());
                if (indexSize == 2) { for (uint32_t i : idx) { const uint16_t s = uint16_t(i); w.put(&s, 2); } }
                else { w.put(idx.data(), idx.size() * 4); }
                w.pad4();
            }
            if (args.cpuOnly || args.cpuCopy) {
                for (const GltfBakeVertex& v : vtx) { w.put(v.pos, 12); }
                w.put(idx.data(), idx.size() * 4);
            }
            meshPaths[om] = path + "/meshes/" + mesh.name;
            {
                GltfBakeFile f;
                f.kind = GltfBakeKind::MESH;
                f.path = meshPaths[om].clone();
                f.file = "meshes/" + mesh.name + ".yrmesh";
                f.bytes = std::move(w.bytes);
                out->files.pushBack(std::move(f));
            }
            for (const cgltf_material* m : slotMaterials) { meshSlots[om].pushBack(m ? materialPaths[size_t(m - data->materials)].clone() : defaultMaterialPath.clone()); }
            if (args.noModel) {
                String slots = "# 칸 → 머티리얼 경로(yr_gltf)\n";
                for (size_t s = 0; s < meshSlots[om].size(); ++s) { slots += String::number(s) + " " + meshSlots[om][s] + "\n"; }
                GltfBakeFile f;
                f.kind = GltfBakeKind::SLOTS;
                f.file = "meshes/" + mesh.name + ".slots";
                f.bytes.assign((const uint8_t*)slots.data(), slots.size());
                out->files.pushBack(std::move(f));
            }
        }

        // ---- 모델
        if (!args.noModel) {
            StringPool strings;
            Array<ModelFileMesh> fileMeshes;
            Array<ModelFileSlot> fileSlots;
            Array<ModelFileNode> fileNodes;
            Array<uint32_t> meshEntry(outMeshes.size(), MODEL_FILE_NONE);
            for (size_t m = 0; m < outMeshes.size(); ++m) {
                if (meshPaths[m].empty()) { continue; }
                ModelFileMesh fm{};
                strings.add(meshPaths[m], &fm.pathOffset, &fm.pathLength);
                fm.firstSlot = uint32_t(fileSlots.size());
                fm.slotCount = uint32_t(meshSlots[m].size());
                for (const String& s : meshSlots[m]) { ModelFileSlot fs{}; strings.add(s, &fs.pathOffset, &fs.pathLength); fileSlots.pushBack(fs); }
                meshEntry[m] = uint32_t(fileMeshes.size());
                fileMeshes.pushBack(fm);
            }
            struct Pending { const cgltf_node* node; uint32_t parent; };
            Array<uint32_t> nodeIndex(data->nodes_count, MODEL_FILE_NONE);   // glTF 노드 → 모델 노드(장면 밖은 NONE)
            Array<const cgltf_node*> fileSource;
            Array<Pending> stack;
            for (size_t i = sceneRoots.size(); i-- > 0;) { stack.pushBack(Pending{ sceneRoots[i], MODEL_FILE_NONE }); }
            while (!stack.empty()) {
                const Pending p = stack.back(); stack.popBack();
                const cgltf_node* n = p.node;
                ModelFileNode fn{};
                strings.add(n->name ? n->name : "", &fn.nameOffset, &fn.nameLength);
                fn.parent = p.parent;
                fn.mesh = n->mesh ? meshEntry[size_t(n->mesh - data->meshes)] : MODEL_FILE_NONE;
                if (n->has_matrix) { decompose(n->matrix, fn.translation, fn.rotation, fn.scale); }
                else {
                    for (int k = 0; k < 3; ++k) { fn.translation[k] = n->has_translation ? n->translation[k] : 0.0f; fn.scale[k] = n->has_scale ? n->scale[k] : 1.0f; }
                    for (int k = 0; k < 4; ++k) { fn.rotation[k] = n->has_rotation ? n->rotation[k] : (k == 3 ? 1.0f : 0.0f); }
                }
                fn.translation[2] = -fn.translation[2];
                for (int k = 0; k < 3; ++k) { fn.translation[k] *= args.scale; }
                fn.rotation[0] = -fn.rotation[0];
                fn.rotation[1] = -fn.rotation[1];
                fn.skin = MODEL_FILE_NONE;
                const uint32_t self = uint32_t(fileNodes.size());
                nodeIndex[size_t(n - data->nodes)] = self;
                fileSource.pushBack(n);
                fileNodes.pushBack(fn);
                for (size_t c = n->children_count; c-- > 0;) { stack.pushBack(Pending{ n->children[c], self }); }
            }
            // ---- 골격(spec-58 AN1): 관절이 모두 장면 안이고 역바인드 행렬을 읽을 수 있는 것만. 관절 행렬 = 관절 모델 공간 · 역바인드.
            Array<ModelFileSkin> fileSkins;
            Array<ModelFileJoint> fileJoints;
            Array<uint32_t> skinEntry(data->skins_count, MODEL_FILE_NONE);
            for (size_t si = 0; si < data->skins_count; ++si) {
                const cgltf_skin& sk = data->skins[si];
                const String skName = outName(si, sk.name);
                bool ok = sk.joints_count > 0;
                for (size_t j = 0; ok && j < sk.joints_count; ++j) { ok = nodeIndex[size_t(sk.joints[j] - data->nodes)] != MODEL_FILE_NONE; }
                if (!ok) { warnings.pushBack("골격 " + skName + ": 관절이 없거나 장면 밖이라 빼고 스킨 메시는 스킨 없이 둠"); continue; }
                const cgltf_accessor* ibm = sk.inverse_bind_matrices;
                if (ibm && (ibm->type != cgltf_type_mat4 || ibm->count < sk.joints_count)) {
                    warnings.pushBack("골격 " + skName + ": 역바인드 행렬이 mat4 가 아니거나 관절보다 적어 뺌"); continue;
                }
                ModelFileSkin fsk{};
                fsk.firstJoint = uint32_t(fileJoints.size());
                fsk.jointCount = uint32_t(sk.joints_count);
                fsk.skeleton = sk.skeleton ? nodeIndex[size_t(sk.skeleton - data->nodes)] : MODEL_FILE_NONE;
                for (size_t j = 0; j < sk.joints_count; ++j) {
                    ModelFileJoint fj{};
                    fj.node = nodeIndex[size_t(sk.joints[j] - data->nodes)];
                    float m[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };   // glTF 열 우선 m[c*4+r]
                    if (ibm) { cgltf_accessor_read_float(ibm, j, m, 16); }
                    // 행 우선으로 옮기며 Z 뒤집기 S·M·S(부호 s_r·s_c), 이동 칸(r < 3, c = 3)에 배율.
                    for (int r = 0; r < 4; ++r) {
                        for (int c = 0; c < 4; ++c) {
                            float v = m[c * 4 + r];
                            if ((r == 2) != (c == 2)) { v = -v; }
                            if (c == 3 && r < 3) { v *= args.scale; }
                            fj.inverseBind[r * 4 + c] = v;
                        }
                    }
                    fileJoints.pushBack(fj);
                }
                skinEntry[si] = uint32_t(fileSkins.size());
                fileSkins.pushBack(fsk);
            }
            for (size_t i = 0; i < fileNodes.size(); ++i) {
                const cgltf_node* n = fileSource[i];
                if (n->skin && fileNodes[i].mesh != MODEL_FILE_NONE) { fileNodes[i].skin = skinEntry[size_t(n->skin - data->skins)]; }
            }

            // ---- 스킨 경계(v3, 앱 요청 E39): 자세마다 관절 상자를 관절 행렬로 옮겨 모읍니다. 스킨한 정점은 제 관절들이 옮긴 자리의 볼록
            // 결합이라 이 상자 안입니다. 자세 = 노드마다 이동 3·회전 4·크기 3(파일 노드와 같은 차례).
            Array<uint32_t> skinnedNodes;
            for (size_t i = 0; i < fileNodes.size(); ++i) { if (fileNodes[i].skin != MODEL_FILE_NONE) { skinnedNodes.pushBack(uint32_t(i)); } }
            Array<float> restPose, pose, globals, poseBounds;
            if (!skinnedNodes.empty()) {
                restPose.resize(fileNodes.size() * 10);
                globals.resize(fileNodes.size() * 12);
                for (size_t i = 0; i < fileNodes.size(); ++i) {
                    std::memcpy(restPose.data() + i * 10, fileNodes[i].translation, 12);
                    std::memcpy(restPose.data() + i * 10 + 3, fileNodes[i].rotation, 16);
                    std::memcpy(restPose.data() + i * 10 + 7, fileNodes[i].scale, 12);
                }
                for (size_t i = 0; i < skinnedNodes.size(); ++i) { for (int c = 0; c < 6; ++c) { poseBounds.pushBack(c < 3 ? FLT_MAX : -FLT_MAX); } }
            }
            auto mulAffine = [](const float* a, const float* b, float* o) {   // 3×4 행 우선, o 는 a·b 와 겹치지 않음
                for (int r = 0; r < 3; ++r) {
                    for (int c = 0; c < 4; ++c) { o[r * 4 + c] = a[r * 4] * b[c] + a[r * 4 + 1] * b[4 + c] + a[r * 4 + 2] * b[8 + c] + (c == 3 ? a[r * 4 + 3] : 0.0f); }
                }
            };
            auto addPose = [&](const Array<float>& trs) {
                for (size_t i = 0; i < fileNodes.size(); ++i) {
                    const float* t = trs.data() + i * 10;
                    const float *q = t + 3, *s = t + 7;
                    const float x = q[0], y = q[1], z = q[2], w = q[3];
                    const float local[12] = {
                        (1 - 2 * (y * y + z * z)) * s[0], 2 * (x * y - w * z) * s[1], 2 * (x * z + w * y) * s[2], t[0],
                        2 * (x * y + w * z) * s[0], (1 - 2 * (x * x + z * z)) * s[1], 2 * (y * z - w * x) * s[2], t[1],
                        2 * (x * z - w * y) * s[0], 2 * (y * z + w * x) * s[1], (1 - 2 * (x * x + y * y)) * s[2], t[2] };
                    if (fileNodes[i].parent == MODEL_FILE_NONE) { std::memcpy(globals.data() + i * 12, local, sizeof(local)); }
                    else { mulAffine(globals.data() + size_t(fileNodes[i].parent) * 12, local, globals.data() + i * 12); }
                }
                for (size_t n = 0; n < skinnedNodes.size(); ++n) {
                    const ModelFileNode& node = fileNodes[skinnedNodes[n]];
                    const ModelFileSkin& skin = fileSkins[node.skin];
                    const Array<float>& boxes = jointBoxes[size_t(fileSource[skinnedNodes[n]]->mesh - data->meshes)];
                    // 항목은 노드 변환을 받으므로 노드 지역으로(Animator3D 의 관절 행렬과 같은 셈). 납작한 노드는 되돌릴 수 없어 뺌.
                    const float* m = globals.data() + size_t(skinnedNodes[n]) * 12;
                    const float c00 = m[5] * m[10] - m[6] * m[9], c10 = m[6] * m[8] - m[4] * m[10], c20 = m[4] * m[9] - m[5] * m[8];
                    const float det = m[0] * c00 + m[1] * c10 + m[2] * c20;
                    if (det == 0.0f) { continue; }
                    const float k = 1.0f / det;
                    float inv[12] = { c00 * k, (m[2] * m[9] - m[1] * m[10]) * k, (m[1] * m[6] - m[2] * m[5]) * k, 0,
                                      c10 * k, (m[0] * m[10] - m[2] * m[8]) * k, (m[2] * m[4] - m[0] * m[6]) * k, 0,
                                      c20 * k, (m[1] * m[8] - m[0] * m[9]) * k, (m[0] * m[5] - m[1] * m[4]) * k, 0 };
                    for (int r = 0; r < 3; ++r) { inv[r * 4 + 3] = -(inv[r * 4] * m[3] + inv[r * 4 + 1] * m[7] + inv[r * 4 + 2] * m[11]); }
                    float* b = poseBounds.data() + n * 6;
                    for (uint32_t j = 0; j < skin.jointCount && size_t(j) * 6 < boxes.size(); ++j) {
                        const float* box = boxes.data() + size_t(j) * 6;
                        if (box[0] > box[3]) { continue; }
                        const ModelFileJoint& fj = fileJoints[skin.firstJoint + j];
                        float jm[12], p[12];
                        mulAffine(globals.data() + size_t(fj.node) * 12, fj.inverseBind, jm);
                        mulAffine(inv, jm, p);
                        for (int r = 0; r < 3; ++r) {
                            float center = p[r * 4 + 3], extent = 0.0f;
                            for (int c = 0; c < 3; ++c) {
                                center += p[r * 4 + c] * (box[c] + box[3 + c]) * 0.5f;
                                extent += std::fabs(p[r * 4 + c]) * (box[3 + c] - box[c]) * 0.5f;
                            }
                            b[r] = yr::min(b[r], center - extent);
                            b[3 + r] = yr::max(b[3 + r], center + extent);
                        }
                    }
                }
            };
            if (!skinnedNodes.empty()) { addPose(restPose); }

            // ---- 애니메이션 클립(spec-58 AN1): glTF 애니메이션 하나 = .yranim 하나. 대상은 노드 이름 id + 모델 노드 번호.
            {
                // 이름이 비었거나 모델 안에서 겹치는 노드(다른 모델에는 쓸 수 없음 — 번호로 찾음)
                Map<String, uint32_t> nameUse;
                for (size_t i = 0; i < fileSource.size(); ++i) {
                    const char* nm = fileSource[i]->name ? fileSource[i]->name : "";
                    ++*nameUse.tryEmplace(String(nm), 0u).first;
                }
                const int animationsTok = walker.find(0, "animations");
                int animTok = (animationsTok >= 0 && tokens[size_t(animationsTok)].type == JSMN_ARRAY
                               && size_t(tokens[size_t(animationsTok)].size) == data->animations_count) ? animationsTok + 1 : -1;
                for (size_t ai = 0; ai < data->animations_count; ++ai) {
                    const cgltf_animation& an = data->animations[ai];
                    const String anName = outName(ai, an.name);
                    const int thisTok = animTok;
                    if (animTok >= 0) { animTok = walker.skip(animTok); }
                    StringPool astr;
                    Array<AnimFileChannel> chans;
                    Array<AnimFileTime> times;
                    Array<float> values;
                    Array<AnimFileEvent> events;
                    uint64_t lengthNs = 0;
                    bool warnedNames = false;
                    for (size_t ci = 0; ci < an.channels_count; ++ci) {
                        const cgltf_animation_channel& ch = an.channels[ci];
                        if (!ch.target_node || !ch.sampler) { continue; }
                        const uint32_t target = nodeIndex[size_t(ch.target_node - data->nodes)];
                        if (target == MODEL_FILE_NONE) { warnings.pushBack("애니메이션 " + anName + ": 장면 밖 노드의 채널을 뺌"); continue; }
                        uint32_t chPath, comps;
                        if (ch.target_path == cgltf_animation_path_type_translation) { chPath = uint32_t(AnimPath::TRANSLATION); comps = 3; }
                        else if (ch.target_path == cgltf_animation_path_type_rotation) { chPath = uint32_t(AnimPath::ROTATION); comps = 4; }
                        else if (ch.target_path == cgltf_animation_path_type_scale) { chPath = uint32_t(AnimPath::SCALE); comps = 3; }
                        else { warnings.pushBack("애니메이션 " + anName + ": 모프 가중치 채널은 아직 받지 않아 뺌(spec-58 2단)"); continue; }
                        const cgltf_animation_sampler& sm = *ch.sampler;
                        const uint32_t interp = sm.interpolation == cgltf_interpolation_type_step ? uint32_t(AnimInterp::STEP)
                                              : sm.interpolation == cgltf_interpolation_type_cubic_spline ? uint32_t(AnimInterp::CUBIC)
                                              : uint32_t(AnimInterp::LINEAR);
                        const size_t keys = sm.input ? sm.input->count : 0;
                        const size_t per = interp == uint32_t(AnimInterp::CUBIC) ? 3 : 1;
                        if (keys == 0 || !sm.output || sm.output->count < keys * per) {
                            warnings.pushBack("애니메이션 " + anName + ": 키가 없거나 값이 모자란 채널을 뺌"); continue;
                        }
                        AnimFileChannel fc{};
                        const char* nm = ch.target_node->name ? ch.target_node->name : "";
                        astr.add(StringView(nm, std::strlen(nm)), &fc.targetNameOffset, &fc.targetNameLength);
                        fc.targetId = animNameId(nm, uint32_t(std::strlen(nm)));
                        fc.targetNode = target;
                        fc.path = chPath; fc.interp = interp; fc.keyCount = uint32_t(keys);
                        fc.firstTime = uint32_t(times.size()); fc.firstValue = uint32_t(values.size());
                        if (!warnedNames && (nm[0] == 0 || *nameUse.find(String(nm)) > 1)) {
                            warnings.pushBack("애니메이션 " + anName + ": 대상 노드 이름이 비었거나 겹쳐 이 모델 전용(번호로 찾음)");
                            warnedNames = true;
                        }
                        bool bad = false;
                        uint64_t prev = 0;
                        for (size_t k = 0; k < keys; ++k) {
                            float ts = 0.0f;
                            cgltf_accessor_read_float(sm.input, k, &ts, 1);
                            if (!(ts >= 0.0f) || !std::isfinite(ts)) { bad = true; break; }
                            const uint64_t ns = uint64_t(std::llround(double(ts) * 1e9));
                            if (k > 0 && ns <= prev) { bad = true; break; }
                            prev = ns;
                            times.pushBack(AnimFileTime{ uint32_t(ns), uint32_t(ns >> 32) });
                        }
                        if (bad) {
                            times.resize(fc.firstTime);
                            warnings.pushBack("애니메이션 " + anName + ": 키 시각이 음수·유한하지 않음·늘어나지 않아 채널을 뺌"); continue;
                        }
                        if (prev > lengthNs) { lengthNs = prev; }
                        for (size_t k = 0; k < keys * per; ++k) {
                            float v[4] = { 0, 0, 0, 0 };
                            cgltf_accessor_read_float(sm.output, k, v, comps);
                            if (chPath == uint32_t(AnimPath::TRANSLATION)) { v[2] = -v[2]; for (int c = 0; c < 3; ++c) { v[c] *= args.scale; } }
                            else if (chPath == uint32_t(AnimPath::ROTATION)) { v[0] = -v[0]; v[1] = -v[1]; }
                            for (uint32_t c = 0; c < comps; ++c) { values.pushBack(v[c]); }
                        }
                        chans.pushBack(fc);
                    }
                    // 사건: 애니메이션 extras.events = [{ "time": 초, "name": "…" }, …](엔진 확장, 시각 순으로 정렬 — 같은 시각은 적은 순서)
                    const int extrasTok = thisTok >= 0 ? walker.find(thisTok, "extras") : -1;
                    const int eventsTok = extrasTok >= 0 ? walker.find(extrasTok, "events") : -1;
                    if (eventsTok >= 0 && tokens[size_t(eventsTok)].type == JSMN_ARRAY) {
                        int e = eventsTok + 1;
                        for (int n = 0; n < tokens[size_t(eventsTok)].size; ++n) {
                            const int tt = walker.find(e, "time"), nt = walker.find(e, "name");
                            if (tt >= 0 && nt >= 0 && walker.isNumber(tt) && tokens[size_t(nt)].type == JSMN_STRING) {
                                const double ts = std::strtod(walker.raw(tt).cStr(), nullptr);
                                if (ts >= 0.0 && std::isfinite(ts)) {
                                    const String nm = walker.str(nt);
                                    const uint64_t ns = uint64_t(std::llround(ts * 1e9));
                                    AnimFileEvent fe{};
                                    fe.time = AnimFileTime{ uint32_t(ns), uint32_t(ns >> 32) };
                                    fe.id = animNameId(nm.data(), uint32_t(nm.size()));
                                    astr.add(nm, &fe.nameOffset, &fe.nameLength);
                                    size_t at = events.size();   // 안정 끼우기(같은 시각은 뒤로)
                                    while (at > 0 && ((uint64_t(events[at - 1].time.hi) << 32) | events[at - 1].time.lo) > ns) { --at; }
                                    events.insert(events.begin() + at, fe);
                                    if (ns > lengthNs) { lengthNs = ns; }
                                }
                                else { warnings.pushBack("애니메이션 " + anName + ": 사건 시각이 음수·유한하지 않아 뺌"); }
                            }
                            else { warnings.pushBack("애니메이션 " + anName + ": time·name 이 없는 사건을 뺌"); }
                            e = walker.skip(e);
                        }
                    }
                    if (chans.empty() && events.empty()) { warnings.pushBack("애니메이션 " + anName + ": 받을 채널이 없어 내지 않음"); continue; }
                    if (lengthNs == 0) { lengthNs = 1; }   // 키 하나뿐인 자세 클립(타임라인 길이는 0 보다 커야 함)
                    // 스킨 경계: 모든 채널의 키 시각(1 ms 안에 붙은 것은 하나로)과 그 사이를 1/30 초(구간마다 많아야 32 조각)로 훑음.
                    // 보간은 재생기(AnimPlayer::sample)와 같음.
                    if (!skinnedNodes.empty() && !chans.empty()) {
                        pose = restPose.clone();
                        Array<uint32_t> cursor(chans.size(), 0u);
                        uint64_t t = 0, segEnd = 0, step = 1;
                        for (;;) {
                            const bool segStart = t >= segEnd;
                            if (segStart) { segEnd = lengthNs; }
                            for (size_t c = 0; c < chans.size(); ++c) {
                                const AnimFileChannel& fc = chans[c];
                                auto keyTime = [&](uint32_t key) { const AnimFileTime& kt = times[fc.firstTime + key]; return (uint64_t(kt.hi) << 32) | kt.lo; };
                                uint32_t& key = cursor[c];
                                while (key + 1 < fc.keyCount && keyTime(key + 1) <= t) { ++key; }
                                if (segStart) {
                                    uint32_t next = keyTime(key) > t ? key : key + 1;
                                    while (next < fc.keyCount && keyTime(next) <= t + 1000000u) { ++next; }
                                    if (next < fc.keyCount) { segEnd = yr::min(segEnd, keyTime(next)); }
                                }
                                const bool rotation = fc.path == uint32_t(AnimPath::ROTATION), cubic = fc.interp == uint32_t(AnimInterp::CUBIC);
                                const uint32_t comps = rotation ? 4 : 3, stride = cubic ? comps * 3 : comps;
                                const float* a = values.data() + fc.firstValue + (cubic ? comps : 0) + size_t(key) * stride;
                                float* dst = pose.data() + size_t(fc.targetNode) * 10 + (rotation ? 3 : fc.path == uint32_t(AnimPath::SCALE) ? 7 : 0);
                                if (t <= keyTime(key) || key + 1 >= fc.keyCount || fc.interp == uint32_t(AnimInterp::STEP)) { std::memcpy(dst, a, comps * sizeof(float)); continue; }
                                const float* b = a + stride;
                                const uint64_t span = keyTime(key + 1) - keyTime(key);
                                const float u = float(double(t - keyTime(key)) / double(span));
                                float wa = 1.0f - u, wb = u, wo = 0.0f, wi = 0.0f;   // 값 둘과 기울기 둘의 무게
                                if (cubic) {
                                    const float u2 = u * u, u3 = u2 * u, dt = float(double(span) * 1e-9);
                                    wa = 2 * u3 - 3 * u2 + 1; wb = 3 * u2 - 2 * u3; wo = (u3 - 2 * u2 + u) * dt; wi = (u3 - u2) * dt;
                                }
                                else if (rotation && a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3] < 0.0f) { wb = -u; }   // 짧은 길
                                float len = 0.0f;
                                for (uint32_t i = 0; i < comps; ++i) {
                                    dst[i] = a[i] * wa + b[i] * wb + (cubic ? a[comps + i] * wo + (b - comps)[i] * wi : 0.0f);
                                    len += dst[i] * dst[i];
                                }
                                if (rotation) { const float inv = len > 0.0f ? 1.0f / std::sqrt(len) : 0.0f; for (int i = 0; i < 4; ++i) { dst[i] *= inv; } }
                            }
                            addPose(pose);
                            if (t >= lengthNs) { break; }
                            if (segStart) {
                                const uint64_t pieces = yr::min((segEnd - t) / 33333333u + 1, uint64_t(32));
                                step = (segEnd - t + pieces - 1) / pieces;
                            }
                            t = yr::min(t + step, segEnd);
                        }
                    }
                    AnimFileHeader ah{};
                    ah.magic = ANIM_FILE_MAGIC; ah.version = ANIM_FILE_VERSION;
                    ah.length = AnimFileTime{ uint32_t(lengthNs), uint32_t(lengthNs >> 32) };
                    ah.loop = uint32_t(AnimLoop::REPEAT);
                    ah.channelCount = uint32_t(chans.size()); ah.eventCount = uint32_t(events.size());
                    ah.timeCount = uint32_t(times.size()); ah.valueCount = uint32_t(values.size());
                    astr.add(anName, &ah.nameOffset, &ah.nameLength);
                    ah.stringBytes = uint32_t(astr.chars.size());
                    ByteWriter aw;
                    aw.put(&ah, sizeof(ah));
                    aw.put(chans.data(), chans.size() * sizeof(AnimFileChannel));
                    aw.put(events.data(), events.size() * sizeof(AnimFileEvent));
                    aw.put(times.data(), times.size() * sizeof(AnimFileTime));
                    aw.put(values.data(), values.size() * sizeof(float));
                    aw.put(astr.chars.data(), astr.chars.size());
                    aw.pad4();
                    GltfBakeFile af;
                    af.kind = GltfBakeKind::ANIM_CLIP;
                    af.path = path + "/anims/" + anName;
                    af.file = "anims/" + anName + ".yranim";
                    af.bytes = std::move(aw.bytes);
                    // cgltf 의 name 은 이스케이프를 풀지 않은 글이라 토큰에서 읽음
                    const int nameTok = thisTok >= 0 ? walker.find(thisTok, "name") : -1;
                    if (nameTok >= 0 && tokens[size_t(nameTok)].type == JSMN_STRING) { af.sourceName = walker.str(nameTok); }
                    out->files.pushBack(std::move(af));
                }
            }

            // 스킨 경계 = 모은 자세의 상자 + 가장 긴 변의 5%(표본 사이·클립 섞기의 여유), 메시 경계(스킨하지 않은 항목도 그림)와 합침
            for (size_t n = 0; n < skinnedNodes.size(); ++n) {
                ModelFileNode& node = fileNodes[skinnedNodes[n]];
                const MeshBounds& mb = meshBounds[size_t(fileSource[skinnedNodes[n]]->mesh - data->meshes)];
                const float* b = poseBounds.data() + n * 6;
                bool ok = true;
                for (int c = 0; c < 6; ++c) { ok = ok && std::isfinite(b[c]); }
                ok = ok && b[0] <= b[3];
                const float pad = ok ? 0.05f * yr::max(b[3] - b[0], yr::max(b[4] - b[1], b[5] - b[2])) : 0.0f;
                for (int c = 0; c < 3; ++c) {
                    node.skinBoundsMin[c] = ok ? yr::min(mb.aabbMin[c], b[c] - pad) : mb.aabbMin[c];
                    node.skinBoundsMax[c] = ok ? yr::max(mb.aabbMax[c], b[3 + c] + pad) : mb.aabbMax[c];
                }
                if (!ok) { warnings.pushBack("스킨 메시 노드 " + String::number(skinnedNodes[n]) + ": 자세의 경계를 셈하지 못해 메시 경계를 씀"); }
            }

            ModelFileHeader h{};
            h.magic = MODEL_FILE_MAGIC; h.version = MODEL_FILE_VERSION;
            h.meshCount = uint32_t(fileMeshes.size()); h.slotCount = uint32_t(fileSlots.size()); h.nodeCount = uint32_t(fileNodes.size());
            h.stringBytes = uint32_t(strings.chars.size());
            h.skinCount = uint32_t(fileSkins.size()); h.jointCount = uint32_t(fileJoints.size());
            ByteWriter w;
            w.put(&h, sizeof(h));
            w.put(fileMeshes.data(), fileMeshes.size() * sizeof(ModelFileMesh));
            w.put(fileSlots.data(), fileSlots.size() * sizeof(ModelFileSlot));
            w.put(fileNodes.data(), fileNodes.size() * sizeof(ModelFileNode));
            w.put(fileSkins.data(), fileSkins.size() * sizeof(ModelFileSkin));
            w.put(fileJoints.data(), fileJoints.size() * sizeof(ModelFileJoint));
            w.put(strings.chars.data(), strings.chars.size());
            w.pad4();
            GltfBakeFile f;
            f.kind = GltfBakeKind::MODEL;
            f.path = path.clone();
            f.file = stem + ".yrmodel";
            f.bytes = std::move(w.bytes);
            out->files.pushBack(std::move(f));
        }
        return true;
    }
}
