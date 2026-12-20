// 초기화의 장 빌트인 부품(spec-12 J2) CPU 단위 시험. tests/unit/stage/build.bat 이 test_stage 와 함께 빌드합니다.
//   풀 칸·씬 등록 수(내리면 0), Transform 부모 잇기, 빌트인 칸 왕복(write → 다시 놓기), 기본 도형 바이트(GPU 블록의 makeQuads 사본과 대조),
//   메시·머티리얼 애셋 기다림·실패(부품만 빔), setter 거절·마무리 실패, 기본 도형 캐시,
//   Animator(spec-58 AN3): FLAT 모델 안쪽 Transform 에 노드 TRS(Manager 길·비트까지 재생기 자세·닿지 않는 노드 그대로·사건), expose rw 쓰기,
//   attachPoint, bind 코드 길, RenderItem 없음·EXPAND 는 잇지 않음, write 왕복.
// GPU 가 없으므로 그래픽스 앞면 함수는 fake_gfx.cpp 의 가짜가 정의합니다(메시는 가짜 핸들, 그 밖은 빈 핸들).

#include "../../../src/scene/yr_stage_scene.h"
#include "../../../src/core/yr_mesh_format.h"
#include "../../../src/core/yr_model_format.h"
#include "../../../src/core/yr_anim_format.h"
#include "../../../src/scene/yr_animator3d.h"
#include "../../../src/core/yr_pack_format.h"
#include "../../../src/core/yr_update.h"
#include "../../../src/platform/yr_file.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../../../src/core/yr_unique_ptr.h"
#include "../../../src/core/yr_array.h"
#include "../../../src/core/yr_string.h"

using namespace yr;

namespace yr {
    extern int g_fakeMeshCreated;
    extern int g_fakeMeshDisposed;
    extern bool g_fakeMeshFail;
}

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

// ---------------------------------------------------------------- 시험 머티리얼(GPU 없이 만들어지는 Material)

struct TestMaterial : Material {
    String tag;
};

namespace yr {
    template<> struct AssetLoader<TestMaterial> {
        static constexpr AssetType TYPE = AssetType::MATERIAL;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = String;
        static bool dependencies(const Array<uint8_t>&, Array<AssetId>*, uint32_t*) { return true; }
        static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            out->assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            *detail = 77;
            return *out != "bad";
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, TestMaterial* out, uint32_t*) {
            out->tag = std::move(staged);
            return true;
        }
    };
}

// ---------------------------------------------------------------- 메모리 팩(형식 섞임)

class MemoryPack {
public:
    void add(AssetType type, const char* path, String bytes) { files.pushBack({ type, path, std::move(bytes) }); }
    bool attach() {
        // 항목은 (타입, 경로) 순.
        Array<size_t> order(files.size());
        for (size_t i = 0; i < order.size(); ++i) { order[i] = i; }
        auto less = [&](size_t a, size_t b) {
            return files[a].type != files[b].type ? uint32_t(files[a].type) < uint32_t(files[b].type) : files[a].path < files[b].path;
        };
        for (size_t i = 0; i < order.size(); ++i) {
            for (size_t j = i + 1; j < order.size(); ++j) {
                if (less(order[j], order[i])) { std::swap(order[i], order[j]); }
            }
        }
        String paths = "t";
        paths.pushBack('\0');
        Array<PackEntry> entries;
        String region;
        for (size_t i : order) {
            PackEntry e{};
            e.type = files[i].type;
            e.pathOffset = uint32_t(paths.size());
            e.pathLength = uint32_t(files[i].path.size());
            paths += files[i].path;
            paths.pushBack('\0');
            e.region = 0;
            while (region.size() % 8) { region.pushBack('\0'); }
            e.offset = region.size();
            e.size = files[i].bytes.size();
            region += files[i].bytes;
            entries.pushBack(e);
        }
        PackFileHeader h{};
        h.magic = PACK_FILE_MAGIC;
        h.version = PACK_FILE_VERSION;
        h.bundleCount = 1;
        h.regionCount = 1;
        h.entryCount = uint32_t(entries.size());
        h.pathBytes = uint32_t(paths.size());
        size_t tableEnd = sizeof(h) + sizeof(PackBundle) + sizeof(PackRegion) + entries.size() * sizeof(PackEntry) + paths.size();
        const size_t regionOffset = (tableEnd + 7) & ~size_t(7);
        h.fileSize = regionOffset + region.size();
        PackBundle b{ 0, 1, 0, 1 };
        PackRegion g{};
        g.codec = PackCodec::NONE;
        g.bundle = 0;
        g.offset = regionOffset;
        g.storedSize = region.size();
        g.rawSize = region.size();
        bytes.assign(size_t(h.fileSize), 0);
        uint8_t* p = bytes.data();
        std::memcpy(p, &h, sizeof(h)); p += sizeof(h);
        std::memcpy(p, &b, sizeof(b)); p += sizeof(b);
        std::memcpy(p, &g, sizeof(g)); p += sizeof(g);
        if (!entries.empty()) { std::memcpy(p, entries.data(), entries.size() * sizeof(PackEntry)); }
        p += entries.size() * sizeof(PackEntry);
        std::memcpy(p, paths.data(), paths.size());
        std::memcpy(bytes.data() + regionOffset, region.data(), region.size());
        return attachAssetPack(bytes.data(), bytes.size());
    }
private:
    struct File { AssetType type; String path; String bytes; };
    Array<File> files;
    Array<uint8_t> bytes;
};

/// CPU 사본만 있는 삼각형 하나짜리 .yrmesh(경계 [-1, 1]³ 중 z 는 [0, 2]).
static String cpuMesh() {
    MeshFileHeader h{};
    h.magic = MESH_FILE_MAGIC;
    h.version = MESH_FILE_VERSION;
    h.flags = MESH_FILE_CPU_COPY;
    h.vertexCount = 3;
    h.positionFormat = uint32_t(MeshPositionFormat::FLOAT3);
    h.indexCount = 3;
    h.indexSize = 4;
    h.partCount = 1;
    h.lodCount = 1;
    h.materialSlotCount = 1;
    h.bounds = { { -1, -1, 0 }, { 1, 1, 2 }, { 0, 0, 1 }, 1.8f };
    MeshFileLod lod{ 0.0f, 0 };
    MeshFilePart part{ 0, 3, 0, 0, h.bounds };
    const float pos[9] = { -1, -1, 0, 1, -1, 1, 0, 1, 2 };
    const uint32_t idx[3] = { 0, 1, 2 };
    String s;
    s.append(reinterpret_cast<const char*>(&h), sizeof(h));
    s.append(reinterpret_cast<const char*>(&lod), sizeof(lod));
    s.append(reinterpret_cast<const char*>(&part), sizeof(part));
    s.append(reinterpret_cast<const char*>(pos), sizeof(pos));
    s.append(reinterpret_cast<const char*>(idx), sizeof(idx));
    return s;
}

/// 부분 n 개(부분 k 는 인덱스 [3k, 3k + 3), 칸 k)짜리 CPU 전용 .yrmesh.
static String cpuMeshParts(uint32_t n) {
    MeshFileHeader h{};
    h.magic = MESH_FILE_MAGIC;
    h.version = MESH_FILE_VERSION;
    h.flags = MESH_FILE_CPU_COPY;
    h.vertexCount = 3;
    h.positionFormat = uint32_t(MeshPositionFormat::FLOAT3);
    h.indexCount = 3 * n;
    h.indexSize = 4;
    h.partCount = n;
    h.lodCount = 1;
    h.materialSlotCount = n;
    h.bounds = { { -1, -1, 0 }, { 1, 1, 2 }, { 0, 0, 1 }, 1.8f };
    MeshFileLod lod{ 0.0f, 0 };
    const float pos[9] = { -1, -1, 0, 1, -1, 1, 0, 1, 2 };
    String s;
    s.append(reinterpret_cast<const char*>(&h), sizeof(h));
    s.append(reinterpret_cast<const char*>(&lod), sizeof(lod));
    for (uint32_t k = 0; k < n; ++k) {
        MeshFilePart part{ 3 * k, 3, k, 0, h.bounds };
        part.bounds.aabbMax[0] = 1.0f + float(k);   // 부분마다 다른 경계
        s.append(reinterpret_cast<const char*>(&part), sizeof(part));
    }
    s.append(reinterpret_cast<const char*>(pos), sizeof(pos));
    for (uint32_t k = 0; k < n; ++k) {
        const uint32_t idx[3] = { 0, 1, 2 };
        s.append(reinterpret_cast<const char*>(idx), sizeof(idx));
    }
    return s;
}

/// .yrmodel 짓기(도구 없이).
struct ModelNodeSpec {
    const char* name;
    uint32_t parent;
    uint32_t mesh;
    float t[3];
    float r[4];
    float s[3];
};
static String cpuModel(const Array<Pair<DeepCopyString, uint32_t>>& meshes, const Array<DeepCopyString>& slots,
                            const Array<ModelNodeSpec>& nodes) {
    String strings;
    auto addString = [&](StringView x, uint32_t* off, uint32_t* len) {
        *off = uint32_t(strings.size());
        *len = uint32_t(x.size());
        strings += x;
    };
    Array<ModelFileMesh> fm;
    uint32_t firstSlot = 0;
    for (const auto& m : meshes) {
        ModelFileMesh x{};
        addString(m.first, &x.pathOffset, &x.pathLength);
        x.firstSlot = firstSlot;
        x.slotCount = m.second;
        firstSlot += m.second;
        fm.pushBack(x);
    }
    Array<ModelFileSlot> fs;
    for (const String& p : slots) {
        ModelFileSlot x{};
        addString(p, &x.pathOffset, &x.pathLength);
        fs.pushBack(x);
    }
    Array<ModelFileNode> fn;
    for (const ModelNodeSpec& n : nodes) {
        ModelFileNode x{};
        addString(n.name, &x.nameOffset, &x.nameLength);
        x.parent = n.parent;
        x.mesh = n.mesh;
        x.skin = MODEL_FILE_NONE;
        std::memcpy(x.translation, n.t, sizeof(x.translation));
        std::memcpy(x.rotation, n.r, sizeof(x.rotation));
        std::memcpy(x.scale, n.s, sizeof(x.scale));
        fn.pushBack(x);
    }
    ModelFileHeader h{ MODEL_FILE_MAGIC, MODEL_FILE_VERSION, uint32_t(fm.size()), uint32_t(fs.size()), uint32_t(fn.size()), uint32_t(strings.size()) };
    String out;
    out.append(reinterpret_cast<const char*>(&h), sizeof(h));
    out.append(reinterpret_cast<const char*>(fm.data()), fm.size() * sizeof(ModelFileMesh));
    out.append(reinterpret_cast<const char*>(fs.data()), fs.size() * sizeof(ModelFileSlot));
    out.append(reinterpret_cast<const char*>(fn.data()), fn.size() * sizeof(ModelFileNode));
    out += strings;
    while (out.size() % 4) { out.pushBack('\0'); }
    return out;
}

static const float Q_Z90[4] = { 0.0f, 0.0f, 0.70710678f, 0.70710678f };

/// 시험 모델: 뿌리(Z 90°·크기 2) 밑 a(메시 0)·b(메시 1, 부분 둘, 비균등 크기) 밑 a(같은 이름), 이름 없는 뿌리(메시 0).
static String sampleModel(const char* mesh0, const char* mesh1) {
    return cpuModel({ { mesh0, 1 }, { mesh1, 2 } }, { "mats/red", "mats/blue", "mats/green" },
                    { { "root", MODEL_FILE_NONE, MODEL_FILE_NONE, { 0, 1, 0 }, { Q_Z90[0], Q_Z90[1], Q_Z90[2], Q_Z90[3] }, { 2, 2, 2 } },
                      { "a", 0, 0, { 1, 0, 0 }, { 0, 0, 0, 1 }, { 1, 1, 1 } },
                      { "b", 0, 1, { 0, 0, 3 }, { 0, 0.6f, 0, 0.8f }, { 1, 3, 1 } },
                      { "a", 2, 0, { 0, 2, 0 }, { 0, 0, 0, 1 }, { 0.5f, 0.5f, 0.5f } },
                      { "", MODEL_FILE_NONE, 0, { -4, 0, 0 }, { 0, 0, 0, 1 }, { 1, 1, 1 } } });
}

static void reap() {
    for (int i = 0; i < 3; ++i) { Updator::update(Duration::ms(1)); }
}

static StageRecord parseOk(const char* text) {
    StageRecord r;
    uint32_t line = 0;
    const StageRecord::Result res = StageRecord::parse(text, std::strlen(text), &r, &line);
    CHECK(res == StageRecord::Result::OK);
    if (res != StageRecord::Result::OK) { std::printf("  parse result %u line %u\n", uint32_t(res), line); }
    return r;
}

static bool near(float a, float b) { return std::fabs(a - b) < 1e-5f; }

// ---------------------------------------------------------------- 기본 도형 바이트

/// tests/gpu/block_lighting.cpp·block_deferred.cpp·block_shadow.cpp 의 makeQuads 사본(블록이 바뀌면 같이 바꿈).
struct BlockV { float px, py, pz, nx, ny, nz, u, v, tx, ty, tz, tw; };
static void blockQuads(const vec3* centers, const vec3* us, const vec3* vs, const vec3* ns, int faces, Array<BlockV>* vtx, Array<uint16_t>* idx) {
    for (int f = 0; f < faces; ++f) {
        const vec3 c = centers[f], u = us[f], v = vs[f], n = ns[f];
        const vec3 corner[4] = { c - u - v, c + u - v, c + u + v, c - u + v };
        const uint16_t b = uint16_t(vtx->size());
        for (int i = 0; i < 4; ++i) { vtx->pushBack({ corner[i].x, corner[i].y, corner[i].z, n.x, n.y, n.z, float(i == 1 || i == 2), float(i >= 2), 0, 0, 0, 1 }); }
        const uint16_t q[6] = { b, uint16_t(b + 1), uint16_t(b + 2), b, uint16_t(b + 2), uint16_t(b + 3) };
        idx->insert(idx->end(), q, q + 6);
    }
}
/// block_shadow.cpp 의 makeBox(lighting·deferred 의 상자도 같은 식).
static void blockBox(const vec3& h, Array<BlockV>* vtx, Array<uint16_t>* idx) {
    const vec3 X(1, 0, 0), Y(0, 1, 0), Z(0, 0, 1);
    const vec3 ns[6] = { X, X * -1.0f, Y, Y * -1.0f, Z, Z * -1.0f };
    const vec3 us[6] = { Y * h.y, Z * h.z, Z * h.z, X * h.x, X * h.x, Y * h.y };
    const vec3 vs[6] = { Z * h.z, Y * h.y, X * h.x, Z * h.z, Y * h.y, X * h.x };
    const vec3 cs[6] = { X * h.x, X * -h.x, Y * h.y, Y * -h.y, Z * h.z, Z * -h.z };
    blockQuads(cs, us, vs, ns, 6, vtx, idx);
}

static bool sameBytes(const char* path, const Array<BlockV>& bv, const Array<uint16_t>& bi) {
    BuiltinShape s;
    if (!BuiltinShape::parse(path, &s)) { std::printf("  parse failed: %s\n", path); return false; }
    Array<BuiltinShape::Vertex> v;
    Array<uint16_t> i;
    s.build(&v, &i);
    static_assert(sizeof(BuiltinShape::Vertex) == sizeof(BlockV) && sizeof(BlockV) == 48, "48B vertex");
    const bool ok = v.size() == bv.size() && i == bi && std::memcmp(v.data(), bv.data(), v.size() * sizeof(BlockV)) == 0;
    if (!ok) { std::printf("  bytes differ: %s (%zu/%zu vertices)\n", path, v.size(), bv.size()); }
    return ok;
}

static void testShapeBytes() {
    // 상자: lighting·deferred 0.6, shadow 의 셋
    const vec3 boxes[4] = { vec3(0.6f, 0.6f, 0.6f), vec3(0.5f, 0.5f, 0.5f), vec3(0.4f, 1.25f, 0.4f), vec3(0.3f, 0.5f, 12.0f) };
    const char* boxPaths[4] = { "yr:box 0.6 0.6 0.6", "yr:box 0.5 0.5 0.5", "yr:box 0.4 1.25 0.4", "yr:box  0.3 0.5   12" };
    for (int k = 0; k < 4; ++k) {
        Array<BlockV> bv;
        Array<uint16_t> bi;
        blockBox(boxes[k], &bv, &bi);
        CHECK(sameBytes(boxPaths[k], bv, bi));
    }
    // 바닥: lighting·deferred (10, 15), shadow (20, 31)
    const float floors[2][2] = { { 10, 15 }, { 20, 31 } };
    const char* floorPaths[2] = { "yr:plane 10 15", "yr:plane 20 31" };
    for (int k = 0; k < 2; ++k) {
        Array<BlockV> bv;
        Array<uint16_t> bi;
        const vec3 c(0, 0, 0), u(0, 0, floors[k][1]), v(floors[k][0], 0, 0), n(0, 1, 0);
        blockQuads(&c, &u, &v, &n, 1, &bv, &bi);
        CHECK(sameBytes(floorPaths[k], bv, bi));
    }
    // 세운 판: deferred 의 pane (0.9, 0.7)
    {
        Array<BlockV> bv;
        Array<uint16_t> bi;
        const vec3 c(0, 0, 0), u(0, 0.7f, 0), v(0.9f, 0, 0), n(0, 0, -1);
        blockQuads(&c, &u, &v, &n, 1, &bv, &bi);
        CHECK(sameBytes("yr:quad 0.9 0.7", bv, bi));
    }
    // 꼭짓점 지정 사각형(J4): 준 꼭짓점·법선이 그대로(위치·법선 바이트), 인덱스 0 1 2 0 2 3, uv·접선은 quads 꼴
    {
        BuiltinShape s;
        CHECK(BuiltinShape::parse("yr:quad4 -20 0 0.2 -20 0 30 0 0 30 0 0 0.2 0 1 0", &s) && s.kind == BuiltinShape::Kind::QUAD4);
        Array<BuiltinShape::Vertex> v;
        Array<uint16_t> i;
        s.build(&v, &i);
        const float want[4][3] = { { -20.0f, 0.0f, 0.2f }, { -20.0f, 0.0f, 30.0f }, { 0.0f, 0.0f, 30.0f }, { 0.0f, 0.0f, 0.2f } };
        bool same = v.size() == 4 && i.size() == 6;
        for (size_t k = 0; same && k < 4; ++k) {
            same = std::memcmp(&v[k].px, want[k], 12) == 0 && v[k].nx == 0 && v[k].ny == 1 && v[k].nz == 0 && v[k].u == float(k == 1 || k == 2) &&
                   v[k].v == float(k >= 2) && v[k].tx == 0 && v[k].ty == 0 && v[k].tz == 0 && v[k].tw == 1;
        }
        const uint16_t wantIdx[6] = { 0, 1, 2, 0, 2, 3 };
        same = same && std::memcmp(i.data(), wantIdx, sizeof(wantIdx)) == 0;
        CHECK(same);
        const AABB3D b = s.bounds();
        CHECK(b.min.x == -20 && b.max.x == 0 && b.min.y == 0 && b.max.y == 0 && b.min.z == 0.2f && b.max.z == 30);
        CHECK(s.size[0] == 0 && s.size[1] == 0 && s.size[2] == 0);
        CHECK(BuiltinShape::parse("yr:quad4 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0", &s));   // 퇴화도 읽음(수는 유한하기만)
        CHECK(!BuiltinShape::parse("yr:quad4 0 0 0 0 0 0 0 0 0 0 0 0 0 0", &s));     // 14
        CHECK(!BuiltinShape::parse("yr:quad4 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0", &s)); // 16
        CHECK(!BuiltinShape::parse("yr:quad4 0 0 0 0 0 0 0 0 0 0 0 0 0 nan 0", &s));
        CHECK(!BuiltinShape::parse("yr:quad4 0 0 0 0 0 0 0 0 0 0 0 0 0 1e39 0", &s)); // float 넘침
        CHECK(!BuiltinShape::parse("yr:quad4 0 0 0 0 0 0 0 0 0 0 0 0 0 0 nan", &s));  // 마지막 수도 봄
        // 꼭짓점 1 만 끝인 축(경계가 네 꼭짓점을 다 봄)과 법선의 마지막 수
        CHECK(BuiltinShape::parse("yr:quad4 0 0 0 5 -3 7 1 1 1 2 2 2 0 0 1", &s));
        const AABB3D b1 = s.bounds();
        CHECK(b1.min.x == 0 && b1.max.x == 5 && b1.min.y == -3 && b1.max.y == 2 && b1.min.z == 0 && b1.max.z == 7);
        v.clear();
        i.clear();
        s.build(&v, &i);
        CHECK(v.size() == 4 && v[0].nx == 0 && v[0].ny == 0 && v[0].nz == 1 && v[3].nz == 1);
    }
    // 구: 개수, 단위 법선, 바깥 감김
    {
        BuiltinShape s;
        CHECK(BuiltinShape::parse("yr:sphere 2 8 4", &s) && s.kind == BuiltinShape::Kind::SPHERE && s.slices == 8 && s.stacks == 4);
        Array<BuiltinShape::Vertex> v;
        Array<uint16_t> i;
        s.build(&v, &i);
        CHECK(v.size() == 9 * 5 && i.size() == 8 * 4 * 6);
        bool unit = true, outward = true;
        int counted = 0;
        for (const auto& x : v) {
            unit = unit && near(x.nx * x.nx + x.ny * x.ny + x.nz * x.nz, 1.0f) && near(x.px, 2 * x.nx) && near(x.py, 2 * x.ny) && x.tw == 1;
        }
        for (size_t t = 0; t < i.size(); t += 3) {
            const auto& a = v[i[t]];
            const auto& b = v[i[t + 1]];
            const auto& c = v[i[t + 2]];
            const vec3 e1(b.px - a.px, b.py - a.py, b.pz - a.pz), e2(c.px - a.px, c.py - a.py, c.pz - a.pz);
            const vec3 n(e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x);
            if (n.x * n.x + n.y * n.y + n.z * n.z < 1e-8f) { continue; }   // 극의 퇴화 삼각형
            ++counted;
            const vec3 m((a.px + b.px + c.px) / 3, (a.py + b.py + c.py) / 3, (a.pz + b.pz + c.pz) / 3);
            outward = outward && (n.x * m.x + n.y * m.y + n.z * m.z) > 0;
        }
        CHECK(unit && outward && counted == 8 * 2 * 2 + 8 * 2);   // 가운데 두 줄은 사각형마다 둘, 극 두 줄은 하나(하나는 퇴화)
        const AABB3D bb = s.bounds();
        CHECK(bb.min.x == -2 && bb.max.y == 2);
    }
    // 경계
    {
        BuiltinShape s;
        CHECK(BuiltinShape::parse("yr:plane 3 4", &s));
        const AABB3D b = s.bounds();
        CHECK(b.min.x == -3 && b.max.x == 3 && b.min.y == 0 && b.max.y == 0 && b.min.z == -4 && b.max.z == 4 && !b.isEmpty());
        CHECK(BuiltinShape::parse("yr:quad 3 4", &s) && s.bounds().max.y == 4 && s.bounds().max.z == 0);
        CHECK(BuiltinShape::parse("yr:box 1 2 3", &s) && s.bounds().min.z == -3);
    }
    // 잘못된 경로
    BuiltinShape s;
    CHECK(BuiltinShape::isReserved("yr:x") && !BuiltinShape::isReserved("meshes/a") && !BuiltinShape::isReserved("yr"));
    CHECK(!BuiltinShape::parse("meshes/box", &s));
    CHECK(!BuiltinShape::parse("yr:box 1 2", &s));
    CHECK(!BuiltinShape::parse("yr:box 1 2 3 4", &s));
    CHECK(!BuiltinShape::parse("yr:box 1 2 x", &s));
    CHECK(!BuiltinShape::parse("yr:box 1 2 3x", &s));
    CHECK(!BuiltinShape::parse("yr:box 1 -2 3", &s));
    CHECK(!BuiltinShape::parse("yr:box 1 0 3", &s));
    CHECK(!BuiltinShape::parse("yr:box 1 inf 3", &s));
    CHECK(!BuiltinShape::parse("yr:cube 1 1 1", &s));
    CHECK(!BuiltinShape::parse("yr:plane 1", &s));
    CHECK(!BuiltinShape::parse("yr:plane 1+2", &s));   // 수 뒤가 공백이 아님
    CHECK(!BuiltinShape::parse("yr:sphere 1 2 2", &s));
    CHECK(!BuiltinShape::parse("yr:sphere 1 3 1", &s));
    CHECK(!BuiltinShape::parse("yr:sphere 1 3.5 2", &s));
    CHECK(!BuiltinShape::parse("yr:sphere 1 256 2", &s));
    CHECK(BuiltinShape::parse("yr:sphere 1 3 2", &s) && BuiltinShape::parse("yr:sphere 1 255 255", &s));
}

// ---------------------------------------------------------------- 시험 장 파일

static const char* const SCENE = R"({ "stage": 1, "nodes": [
    { "key": "floor", "parts": [
        { "type": "Transform", "position": [0, -0.6, 10] },
        { "type": "RenderItem", "mesh": "yr:plane 10 15", "material": "mats/floor", "motion": "STATIC" } ],
      "children": [
        { "key": "box", "parts": [
            { "type": "RenderItem", "mesh": "yr:box 0.6 0.6 0.6", "material": "mats/red", "boundsMin": [-0.9, -0.9, -0.9], "boundsMax": [0.9, 0.9, 0.9] },
            { "type": "Transform", "position": [1, 0.6, 0], "rotation": [0, 0.19866933, 0, 0.98006658] } ] },
        { "key": "rock", "parts": [
            { "type": "Transform", "position": [0, 0, 2] },
            { "type": "RenderItem", "mesh": "meshes/tri", "material": "mats/red", "motion": "SEMI" } ] } ] },
    { "key": "sun", "parts": [ { "type": "Transform", "rotation": [0.38268343, 0, 0, 0.92387953] },
        { "type": "Light", "kind": "DIRECTIONAL", "color": [1, 0.95, 0.85], "intensity": 1.2, "rayShadow": true, "contactShadow": "OFF" } ] },
    { "key": "spot", "parts": [ { "type": "Transform", "position": [-4, 3.5, 4] },
        { "type": "Light", "kind": "SPOT", "range": 16, "intensity": 45, "spotAngles": [0.35, 0.55], "motion": "STATIC" } ] },
    { "key": "wall", "parts": [ { "type": "Transform", "position": [0, 0, 3] },
        { "type": "Occluder", "shape": "SPHERE", "center": [0, 1, 0], "extent": [2, 0, 0] } ] },
    { "key": "cam", "parts": [ { "type": "Transform", "position": [0, 2, -1] },
        { "type": "Camera", "fovY": 0.9, "near": 0.1, "far": 100 } ] }
] })";


static const char* const FAILS = R"({ "stage": 1, "nodes": [
    { "key": "a", "parts": [ { "type": "Transform" },
        { "type": "RenderItem", "mesh": "yr:box 1 1 1", "material": "mats/bad" } ] },
    { "key": "b", "parts": [ { "type": "Transform" },
        { "type": "RenderItem", "mesh": "meshes/none", "material": "mats/red" },
        { "type": "Light", "intensity": 2 } ] },
    { "key": "c", "parts": [ { "type": "RenderItem", "mesh": "yr:box 1 1 1", "material": "mats/bad" } ] },
    { "key": "d", "parts": [ { "type": "RenderItem", "mesh": "yr:box 2 2 2" } ] }
] })";

// ---------------------------------------------------------------- 시험

static void testPlaceAndUnload(AssetManager& assets, const StageRegistry& reg, StageSceneContext& ctx, Scene3D<>& scene) {
    const int meshes0 = g_fakeMeshCreated;
    {
        Stage s;
        CHECK(s.loadSync(assets, "scene.yrstage", reg));
        CHECK(s.failures() == 0 && s.lastReason() == Stage::Reason::NONE);
        CHECK(s.stats().assets == 5 && s.stats().assetOrders == 3);   // 도형 둘은 맥락이, 메시 하나·머티리얼 둘은 관리자가
        const StageSceneContext::Stats st = ctx.stats();
        CHECK(st.transforms == 7 && st.items == 3 && st.itemsRegistered == 3 && st.lights == 2 && st.lightsRegistered == 2);
        CHECK(st.occluders == 1 && st.occludersRegistered == 1 && st.shapes == 2);
        CHECK(g_fakeMeshCreated == meshes0 + 2);

        // Transform 부모: box·rock 은 floor 의 자식, 지역 값은 파일 그대로
        const Entity box = s.find(StageKey("box"));
        const auto bt = box.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
        CHECK(bt && near(bt->transform->getLocalPosition().x, 1.0f) && near(bt->transform->getLocalPosition().y, 0.6f));
        const vec3 g = bt->transform->getGlobalPosition();
        CHECK(near(g.x, 1.0f) && near(g.y, 0.0f) && near(g.z, 10.0f));
        const auto rt = s.find(StageKey("rock")).getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
        CHECK(rt && near(rt->transform->getGlobalPosition().z, 12.0f) && near(rt->transform->getGlobalPosition().y, -0.6f));

        // 렌더 항목: 출처·기하·경계·머티리얼·구분
        const auto bi = box.getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
        CHECK(bi && bi->shape && !bi->mesh && bi->item->getGeometry().count == 36 && bi->item->getGeometry().mesh);
        CHECK(bi->item->getLocalAABB().max.x == 0.9f && bi->item->getMotion() == SceneMotion::DYNAMIC);
        CHECK(bi->item->getMaterial() && static_cast<TestMaterial*>(bi->item->getMaterial())->tag == "red");
        CHECK(near(bi->item->source.getGlobalTransform().col(3).x, 1.0f));   // 출처가 노드 Transform 을 당김
        const auto fi = s.find(StageKey("floor")).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
        CHECK(fi && fi->item->getGeometry().count == 6 && fi->item->getMotion() == SceneMotion::STATIC && fi->item->getLocalAABB().max.z == 15.0f);
        CHECK(static_cast<TestMaterial*>(fi->item->getMaterial())->tag == "floor");
        const auto ri = s.find(StageKey("rock")).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
        CHECK(ri && ri->mesh && !ri->shape && ri->item->getGeometry().count == 3 && !ri->item->getGeometry().mesh);   // CPU 사본만인 메시
        CHECK(ri->item->getLocalAABB().max.z == 2.0f && ri->item->getMotion() == SceneMotion::SEMI);
        CHECK(ri->item->getMaterial() == bi->item->getMaterial());   // 같은 경로는 한 애셋

        // 빛·가리개·카메라
        const auto sun = s.find(StageKey("sun")).getComponent<StageLight, NEVER, 0, Reap::MarkCompact>();
        CHECK(sun && sun->light->getType() == LightType::DIRECTIONAL && near(sun->light->getIntensity(), 1.2f) && near(sun->light->getColor().y, 0.95f));
        const auto spot = s.find(StageKey("spot")).getComponent<StageLight, NEVER, 0, Reap::MarkCompact>();
        CHECK(spot && spot->light->getType() == LightType::SPOT && near(spot->light->getOuterAngle(), 0.55f) && spot->light->getMotion() == SceneMotion::STATIC);
        // 그림자 칸(J4): 적은 값, 안 적으면 엔진 기본(끔·BY_TYPE)
        CHECK(sun && sun->light->hasRayShadow() && sun->light->getContactShadow() == LightContactShadow::OFF);
        CHECK(!spot->light->hasRayShadow() && spot->light->getContactShadow() == LightContactShadow::BY_TYPE);
        CHECK(near(spot->light->source.getGlobalTransform().col(3).y, 3.5f));
        const auto wall = s.find(StageKey("wall")).getComponent<StageOccluder, NEVER, 0, Reap::MarkCompact>();
        CHECK(wall && wall->occluder->getShape() == OccluderShape::SPHERE && wall->occluder->getRadius() == 2.0f && wall->occluder->getCenter().y == 1.0f);
        CHECK(near(wall->occluder->source.getGlobalTransform().col(3).z, 3.0f));
        // 씬에 실제로 등록됨: 다시 더하면 거절(알림), 빼고 다시 더하면 됨
        CHECK(!scene.add(bi->item) && !scene.addLight(sun->light) && !scene.addOccluder(wall->occluder));
        scene.removeLight(sun->light);
        CHECK(scene.addLight(sun->light));
        const auto cam = s.find(StageKey("cam")).getComponent<StageCamera, NEVER, 0, Reap::MarkCompact>();
        CHECK(cam && cam->transform && near(cam->fovY, 0.9f) && cam->zFar == 100.0f);
        {
            View3D view;
            CHECK(cam->applyTo(view));
            CHECK(near(view.camera.getGlobalTransform().col(3).y, 2.0f));
            StageCamera ortho;
            ortho.projection = StageCamera::Projection::ORTHOGRAPHIC;
            CHECK(!ortho.applyTo(view));   // Transform 없음
            ortho.transform = cam->transform;
            CHECK(!ortho.applyTo(view));   // 직교는 far 가 있어야 함
            ortho.zFar = 50.0f;
            CHECK(ortho.applyTo(view));
        }

        // 런타임에 부품을 떼면 풀 칸과 씬 등록이 놓임
        s.find(StageKey("spot")).removeComponent<StageLight, NEVER, 0, Reap::MarkCompact>();
        reap();
        CHECK(ctx.stats().lights == 1 && ctx.stats().lightsRegistered == 1);
    }
    // 장이 내려가면(소멸) 풀 칸·씬 등록이 0
    reap();
    const StageSceneContext::Stats st = ctx.stats();
    CHECK(st.transforms == 0 && st.items == 0 && st.lights == 0 && st.occluders == 0);
    CHECK(st.itemsRegistered == 0 && st.lightsRegistered == 0 && st.occludersRegistered == 0);
    CHECK(st.shapes == 2);   // 도형 캐시는 맥락 수명

    // 다시 놓으면 도형은 캐시에서(메시를 다시 만들지 않음)
    const int meshes1 = g_fakeMeshCreated;
    {
        Stage s;
        CHECK(s.loadSync(assets, "scene.yrstage", reg));
        CHECK(g_fakeMeshCreated == meshes1 && ctx.stats().items == 3);
        s.unload();
        CHECK(s.state() == Stage::State::UNLOADED);
    }
    reap();
    CHECK(ctx.stats().items == 0 && ctx.stats().transforms == 0);
}

static void testAssetFailures(AssetManager& assets, const StageRegistry& reg, StageSceneContext& ctx) {
    {
        Stage s;
        CHECK(s.loadSync(assets, "fails.yrstage", reg));   // 애셋 실패에도 READY
        CHECK(s.state() == Stage::State::READY);
        // a·c: 머티리얼 실패로 RenderItem 만 빠짐, b: 메시 없음으로 RenderItem 만 빠짐(Light 는 붙음)
        CHECK(s.stats().partsDropped == 3 && s.failures() == 3 && s.lastReason() == Stage::Reason::ASSET_FAILED);
        CHECK(s.find(StageKey("a")).getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>());
        CHECK(!s.find(StageKey("a")).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>());
        CHECK(!s.find(StageKey("b")).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>());
        CHECK(s.find(StageKey("b")).getComponent<StageLight, NEVER, 0, Reap::MarkCompact>());
        // d: 머티리얼 없이 도형만(그려지지는 않지만 등록됨), Transform 없음 → 출처 항등
        const auto d = s.find(StageKey("d")).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
        CHECK(d && !d->item->getMaterial() && !d->item->source.hasParent());
        CHECK(ctx.stats().items == 1 && ctx.stats().itemsRegistered == 1 && ctx.stats().lights == 1);
        // 마지막 실패 애셋의 결과(순서: 모으기 순서로 mats/bad(DECODE) 가 먼저, meshes/none(READ) 가 뒤에 끝나면 READ)
        CHECK(s.loadResult() == AssetLoadResult::DECODE || s.loadResult() == AssetLoadResult::READ);
    }
    reap();
    CHECK(ctx.stats().items == 0 && ctx.stats().lights == 0 && ctx.stats().transforms == 0);

    // 도형 메시 생성 실패: 그 부품만 빔, 캐시에 남지 않음
    {
        g_fakeMeshFail = true;
        const uint32_t shapes = ctx.stats().shapes;
        StageRecord r = parseOk(R"({ "stage": 1, "nodes": [ { "key": "x", "parts": [ { "type": "RenderItem", "mesh": "yr:box 3 3 3" } ] },
                                                         { "key": "y", "parts": [ { "type": "RenderItem", "mesh": "yr:sphere 1 4 3" } ] } ] })");
        Stage s;
        CHECK(s.place(r, reg));
        CHECK(s.stats().partsDropped == 2 && s.lastReason() == Stage::Reason::ASSET_FAILED && s.loadResult() == AssetLoadResult::DECODE && s.loadDetail() == 2);
        CHECK(ctx.stats().shapes == shapes && ctx.stats().shapeFailures == 2);
        g_fakeMeshFail = false;
        // 잘못된 도형 경로
        Stage t;
        StageRecord bad = parseOk(R"({ "stage": 1, "nodes": [ { "parts": [ { "type": "RenderItem", "mesh": "yr:box 1" } ] } ] })");
        CHECK(t.place(bad, reg) && t.stats().partsDropped == 1 && t.loadDetail() == 1);
        // 관리자 없는 place: 팩 경로는 NO_LOADER
        Stage u;
        StageRecord pack = parseOk(R"({ "stage": 1, "nodes": [ { "parts": [ { "type": "RenderItem", "mesh": "meshes/tri" } ] } ] })");
        CHECK(u.place(pack, reg) && u.stats().partsDropped == 1 && u.loadResult() == AssetLoadResult::NO_LOADER);
    }
    reap();
    CHECK(ctx.stats().items == 0);
}

static void testFieldErrors(const StageRegistry& reg, StageSceneContext& ctx) {
    StageRecord r = parseOk(R"({ "stage": 1, "nodes": [
        { "key": "t", "parts": [ { "type": "Transform", "rotation": [0, 0, 0, 2], "position": [1, 2, 3], "scale": [2, 2, 2] } ] },
        { "key": "l", "parts": [ { "type": "Light", "color": [-1, 0, 0], "intensity": -1, "range": 0, "spotAngles": [0.6, 0.5], "kind": "POINT" } ] },
        { "key": "o", "parts": [ { "type": "Occluder", "extent": [0, 1, 1], "center": [1, 1, 1] } ] },
        { "key": "e", "parts": [ { "type": "RenderItem" } ] },
        { "key": "c", "parts": [ { "type": "Camera" } ] },
        { "key": "m", "parts": [ { "type": "Light", "motion": "SLOW", "contactShadow": "SOMETIMES", "rayShadow": true } ] },
        { "key": "s", "parts": [ { "type": "Occluder", "extent": [2, 3, 1], "shape": "SPHERE" } ] },
        { "key": "f", "parts": [ { "type": "RenderItem", "mesh": "yr:box 1 1 1", "first": 6 } ] }
    ] })");
    {
        Stage s;
        CHECK(s.place(r, reg));
        // 회전·색·세기·범위·각·반 크기(6) + 경계 없는 항목·Transform 없는 카메라(2, 마무리) + 모르는 enum 이름(2)
        CHECK(s.failures() == 10);
        const auto t = s.find(StageKey("t")).getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
        CHECK(t && t->transform->getLocalRotation().w == 1.0f && t->transform->getLocalPosition().z == 3.0f && t->transform->getLocalScale().x == 2.0f);
        const auto l = s.find(StageKey("l")).getComponent<StageLight, NEVER, 0, Reap::MarkCompact>();
        CHECK(l && l->light->getColor().x == 1.0f && l->light->getIntensity() == 1.0f && l->light->getRange() == 10.0f && l->light->getType() == LightType::POINT);
        const auto m = s.find(StageKey("m")).getComponent<StageLight, NEVER, 0, Reap::MarkCompact>();
        CHECK(m && m->light->getContactShadow() == LightContactShadow::BY_TYPE && m->light->hasRayShadow());   // 틀린 칸만 그대로
        const auto o = s.find(StageKey("o")).getComponent<StageOccluder, NEVER, 0, Reap::MarkCompact>();
        CHECK(o && o->occluder->getHalfExtent().x == 0.5f && o->occluder->getCenter().x == 1.0f);
        CHECK(ctx.stats().items == 2 && ctx.stats().itemsRegistered == 1);   // e 는 경계가 없어 등록 안 됨
        const auto c = s.find(StageKey("c")).getComponent<StageCamera, NEVER, 0, Reap::MarkCompact>();
        CHECK(c && !c->transform);
        const auto sp = s.find(StageKey("s")).getComponent<StageOccluder, NEVER, 0, Reap::MarkCompact>();
        CHECK(sp && sp->occluder->getShape() == OccluderShape::SPHERE && sp->occluder->getRadius() == 2.0f);   // 반 크기 x 가 반지름
        const auto f = s.find(StageKey("f")).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
        CHECK(f && f->item->getGeometry().first == 6 && f->item->getGeometry().count == 30);   // count 0 이면 first 뒤 전부
    }
    reap();
    CHECK(ctx.stats().items == 0 && ctx.stats().lights == 0 && ctx.stats().occluders == 0);
}

static void testRoundtrip(const StageRegistry& reg, StageSceneContext& ctx) {
    // 관리자 없이 놓을 수 있는 것(도형·빌트인)으로 write → parse → place → write 가 같은지, 값이 파일 그대로인지
    const char* text = R"({ "stage": 1, "nodes": [
        { "key": "root", "parts": [ { "type": "Transform", "position": [1, 2, 3], "scale": [1, 2, 1] } ],
          "children": [
            { "key": "item", "parts": [ { "type": "Transform", "position": [0, 1, 0], "rotation": [0, 0.6, 0, 0.8] },
                { "type": "RenderItem", "mesh": "yr:box 0.5 1 2", "motion": "SEMI", "first": 6, "count": 12 } ] },
            { "key": "lamp", "parts": [ { "type": "Light", "kind": "SPOT", "color": [0.5, 0.25, 1], "intensity": 3, "range": 7, "spotAngles": [0.25, 0.5], "motion": "STATIC", "rayShadow": true, "contactShadow": "ON" } ] },
            { "key": "occ", "parts": [ { "type": "Occluder", "shape": "QUAD", "center": [0, 0, 1], "extent": [2, 3, 0], "motion": "SEMI" } ] },
            { "key": "eye", "parts": [ { "type": "Transform" }, { "type": "Camera", "projection": "ORTHOGRAPHIC", "height": 6, "near": 0.5, "far": 40 } ] }
          ] }
    ] })";
    StageRecord r = parseOk(text);
    String a, b;
    {
        Stage s;
        CHECK(s.place(r, reg) && s.failures() == 0);
        a = s.write(reg);
        const auto it = s.find(StageKey("item")).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
        CHECK(it && it->item->getGeometry().first == 6 && it->item->getGeometry().count == 12 && it->item->getLocalAABB().max.z == 2.0f);
        // 쓰기는 객체의 지금 값: 런타임에 바꾼 색이 들어감
        s.find(StageKey("lamp")).getComponent<StageLight, NEVER, 0, Reap::MarkCompact>()->light->setColor(vec3(0.5f, 0.25f, 0.75f));
        const String changed = s.write(reg);
        CHECK(changed != a && changed.find("0.75") != String::NPOS);
    }
    reap();
    {
        StageRecord r2 = parseOk(a.cStr());
        Stage s;
        CHECK(s.place(r2, reg) && s.failures() == 0);
        b = s.write(reg);
        const auto lamp = s.find(StageKey("lamp")).getComponent<StageLight, NEVER, 0, Reap::MarkCompact>();
        CHECK(lamp && lamp->light->getType() == LightType::SPOT && lamp->light->getRange() == 7.0f && lamp->light->getMotion() == SceneMotion::STATIC);
        CHECK(lamp->light->hasRayShadow() && lamp->light->getContactShadow() == LightContactShadow::ON);
        const auto occ = s.find(StageKey("occ")).getComponent<StageOccluder, NEVER, 0, Reap::MarkCompact>();
        CHECK(occ && occ->occluder->getShape() == OccluderShape::QUAD && occ->occluder->getHalfExtent().y == 3.0f && occ->occluder->getMotion() == SceneMotion::SEMI);
        const auto eye = s.find(StageKey("eye")).getComponent<StageCamera, NEVER, 0, Reap::MarkCompact>();
        CHECK(eye && eye->projection == StageCamera::Projection::ORTHOGRAPHIC && eye->height == 6.0f && eye->zFar == 40.0f);
        const auto it = s.find(StageKey("item")).getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
        CHECK(it && near(it->transform->getLocalRotation().y, 0.6f) && near(it->transform->getGlobalPosition().y, 4.0f));   // 부모 배율 2
        CHECK(ctx.stats().itemsRegistered == 1 && ctx.stats().occludersRegistered == 1 && ctx.stats().lightsRegistered == 1);
    }
    CHECK(a == b);
    if (a != b) { std::printf("--- a\n%s--- b\n%s", a.cStr(), b.cStr()); }
    CHECK(a.find("\"mesh\": \"yr:box 0.5 1 2\"") != String::NPOS && a.find("\"kind\": \"SPOT\"") != String::NPOS);
    CHECK(a.find("\"rayShadow\": true") != String::NPOS && a.find("\"contactShadow\": \"ON\"") != String::NPOS);
    reap();
}

static void testAsync(AssetManager& assets, const StageRegistry& reg, StageSceneContext& ctx) {
    // 장 파일이 캐시에 있어도 애셋을 기다리는 동안 LOADING(반쯤 놓인 장 없음)
    Stage s;
    const AssetOrder o = s.load(assets, "async.yrstage", reg);
    CHECK(o != 0);
    CHECK(s.state() == Stage::State::LOADING && s.nodeCount() == 0 && ctx.stats().items == 0);
    for (int i = 0; i < 2000 && s.state() == Stage::State::LOADING; ++i) { Updator::update(Duration::ms(1)); }
    CHECK(s.state() == Stage::State::READY && ctx.stats().items == 1 && ctx.stats().itemsRegistered == 1);
    CHECK(s.find(StageKey("q")).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>()->item->getMaterial());
    s.unload();
    // 애셋을 기다리는 동안 내리면 애셋 주문도 취소, 아무것도 놓이지 않음
    Stage c;
    const AssetOrder co = c.load(assets, "async2.yrstage", reg);
    CHECK(co != 0 && c.state() == Stage::State::LOADING);
    assets.wait(co);   // 장 파일만 끝냄 → 애셋을 주문하고 기다림
    CHECK(c.state() == Stage::State::LOADING && c.stats().assetOrders == 1);
    c.unload();
    for (int i = 0; i < 100; ++i) { Updator::update(Duration::ms(1)); }
    CHECK(c.state() == Stage::State::UNLOADED && c.nodeCount() == 0);
    reap();
    CHECK(ctx.stats().items == 0 && ctx.stats().transforms == 0);
}

/// 손으로 펼친 사슬(block_mesh 의 expand 와 같은 차례: 잇고 → 지역 → 전단 0). host 가 있으면 그 밑.
static void handChain(const ModelAsset& m, Transform3D<>* host, UniquePtr<Transform3D<>[]>* out) {
    *out = makeUnique<Transform3D<>[]>(m.nodeCount());
    for (uint32_t i = 0; i < m.nodeCount(); ++i) {
        const ModelNode& n = m.node(i);
        Transform3D<>& t = (*out)[i];
        Transform3D<>* parent = n.parent != MODEL_FILE_NONE ? &(*out)[n.parent] : host;
        if (parent) { parent->addChild(&t); }
        t.setLocalPosition(vec3(n.translation[0], n.translation[1], n.translation[2]));
        t.setLocalRotation(quat(n.rotation[0], n.rotation[1], n.rotation[2], n.rotation[3]));
        t.setLocalScale(vec3(n.scale[0], n.scale[1], n.scale[2]));
        t.setLocalShear(Transform3D<>::Shear());
    }
}

static bool sameMatrix(const Transform3D<>& a, const Transform3D<>& b) {
    const auto x = a.getGlobalTransform(), y = b.getGlobalTransform();
    return std::memcmp(&x, &y, sizeof(x)) == 0;
}

static void testModel(AssetManager& assets, const StageRegistry& reg, StageSceneContext& ctx, Scene3D<>& scene) {
    const StageSceneContext::Stats base = ctx.stats();
    AssetRef<ModelAsset> model;
    {
        AssetReceipt<ModelAsset> rc;
        assets.order<ModelAsset>("models/m", &rc);
        assets.wait(rc.order());
        CHECK(rc.status() == AssetReceipt<ModelAsset>::Status::RECEIVED);
        model = rc.ref();
    }
    if (!model) { return; }
    // ---- FLAT: 노드 하나, 항목은 부분마다(1 + 2 + 1 + 1), 안쪽 Transform 은 모델 노드마다. 같은 모델 둘은 해석 데이터 하나.
    {
        Stage s;
        CHECK(s.loadSync(assets, "flat.yrstage", reg));
        CHECK(s.failures() == 0 && s.lastReason() == Stage::Reason::NONE && s.nodeCount() == 2 && s.stats().expanded == 0);
        CHECK(s.stats().assets == 1 + 2 + 3);   // 모델 하나(두 번 써도), 메시 둘, 머티리얼 셋
        const StageSceneContext::Stats st = ctx.stats();
        CHECK(st.items == base.items + 10 && st.itemsRegistered == base.itemsRegistered + 10);
        CHECK(st.transforms == base.transforms + 1 + 5 + 5);   // 노드 Transform 하나 + 안쪽 5 × 2
        const Entity e = s.find(StageKey("flat"));
        const auto r = e.getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
        const auto t = e.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
        const auto r2 = s.find(StageKey("again")).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
        CHECK(r && t && r2 && r->model && r->model.get() == r2->model.get() && r->model->model.get() == model.get());
        CHECK(r->item == nullptr && r->items.size() == 5 && r->inner.size() == 5 && r->form == StageRenderItem::Form::FLAT);
        if (r && t && r->items.size() == 5 && r->inner.size() == 5) {
            UniquePtr<Transform3D<>[]> hand;
            Transform3D<> host;
            host.setLocalPosition(vec3(5, 0, 0));
            handChain(*model, &host, &hand);
            bool same = true;
            for (uint32_t i = 0; i < 5; ++i) { same = same && sameMatrix(*r->inner[i], hand[i]); }
            CHECK(same);
            // 항목: 노드 차례 → 부분 차례, 머티리얼은 모델의 칸, 출처는 그 노드의 안쪽 칸, motion 은 모든 항목
            const char* tags[5] = { "red", "blue", "green", "red", "red" };
            const uint32_t nodeOf[5] = { 1, 2, 2, 3, 4 };
            bool items = true;
            for (uint32_t i = 0; i < 5; ++i) {
                const RenderItem3D<>* it = r->items[i];
                items = items && it->getMaterial() && static_cast<TestMaterial*>(it->getMaterial())->tag == tags[i];
                items = items && it->getMotion() == SceneMotion::SEMI && it->getGeometry().count == 3;
                const cmat4 x = it->source.getGlobalTransform(), y = hand[nodeOf[i]].getGlobalTransform();
                items = items && std::memcmp(&x, &y, sizeof(cmat4)) == 0;
            }
            CHECK(items);
            CHECK(r->items[1]->getGeometry().first == 0 && r->items[2]->getGeometry().first == 3 && r->items[2]->getLocalAABB().max.x == 2.0f);
        }
        // write: 모델 경로 + form, 노드는 둘 그대로
        const String w = s.write(reg);
        CHECK(w.find("\"model\": \"models/m\"") != String::NPOS && w.find("\"form\": \"FLAT\"") != String::NPOS);
        CHECK(w.find("\"motion\": \"SEMI\"") != String::NPOS);   // 모델 항목의 motion 도 씀
    }
    reap();
    CHECK(ctx.stats().items == base.items && ctx.stats().transforms == base.transforms && ctx.stats().itemsRegistered == base.itemsRegistered);
    // ---- EXPAND: 모델 노드 다섯이 장 노드로. 열쇠 "host/이름", 겹친 "a" 둘과 빈 이름은 열쇠 없음(실패 3).
    String written;
    {
        Stage s;
        CHECK(s.loadSync(assets, "expand.yrstage", reg));
        CHECK(s.state() == Stage::State::READY && s.failures() == 3 && s.lastReason() == Stage::Reason::EXPAND_KEY);
        CHECK(s.nodeCount() == 2 + 5 && s.stats().expanded == 5 && s.stats().nodes == 7);
        const Entity host = s.find(StageKey("host"));
        const Entity root = s.find(StageKey("host/root"));
        const Entity b = s.find(StageKey("host/b"));
        CHECK(!detail::EntityInternal::isEmpty(root) && !detail::EntityInternal::isEmpty(b));
        CHECK(detail::EntityInternal::isEmpty(s.find(StageKey("host/a"))) && detail::EntityInternal::isEmpty(s.find(StageKey("host/"))));
        CHECK(s.parent(StageKey("host/root")) == host && s.parent(StageKey("host/b")) == root);
        const StageSceneContext::Stats st = ctx.stats();
        CHECK(st.items == base.items + 5 + 1 && st.itemsRegistered == base.itemsRegistered + 5 + 1);   // + look
        CHECK(st.transforms == base.transforms + 1 + 5);
        const auto hr = host.getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
        CHECK(hr && hr->items.empty() && hr->item == nullptr && hr->form == StageRenderItem::Form::EXPAND);
        const auto br = b.getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
        const auto bt = b.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
        const auto ht = host.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
        CHECK(br && bt && ht && br->items.size() == 2 && br->model.get() == hr->model.get());
        if (br && br->items.size() == 2) {
            // 머티리얼은 모델의 칸(메시 1 의 칸 1·2), motion 은 펼친 부품의 값
            const Material* m0 = br->items[0]->getMaterial();
            const Material* m1 = br->items[1]->getMaterial();
            CHECK(m0 && m1 && static_cast<const TestMaterial*>(m0)->tag == "blue" && static_cast<const TestMaterial*>(m1)->tag == "green");
            CHECK(br->items[0]->getMotion() == SceneMotion::SEMI && br->items[1]->getMotion() == SceneMotion::SEMI);
        }
        CHECK(!root.getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>());   // 메시 없는 노드는 Transform 만
        if (bt && ht) {
            UniquePtr<Transform3D<>[]> hand;
            Transform3D<> h2;
            h2.setLocalPosition(vec3(0, 0, 7));
            handChain(*model, &h2, &hand);
            CHECK(sameMatrix(*bt->transform, hand[2]));
            if (br && br->items.size() == 2) {
                const cmat4 x = br->items[1]->source.getGlobalTransform(), y = hand[2].getGlobalTransform();
                CHECK(std::memcmp(&x, &y, sizeof(cmat4)) == 0);
            }
            CHECK(sameMatrix(*root.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>()->transform, hand[0]));
        }
        // 시트 참조가 펼친 노드를 가리킴(풀기는 펼친 뒤)
        const auto lk = s.find(StageKey("look")).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
        CHECK(bool(lk));
        written = s.write(reg);
        CHECK(written.find("host/") == String::NPOS && written.find("\"root\"") == String::NPOS);
        CHECK(written.find("\"form\": \"EXPAND\"") != String::NPOS);
        // detach: 펼친 노드도 떼어 감
        ScopedEntity taken = s.detach(StageKey("host/b"));
        CHECK(taken && s.nodeCount() == 6 && detail::EntityInternal::isEmpty(s.find(StageKey("host/b"))));
    }
    reap();
    CHECK(ctx.stats().items == base.items && ctx.stats().transforms == base.transforms && ctx.stats().itemsRegistered == base.itemsRegistered);
    // 왕복: 쓴 것을 다시 놓으면 같은 노드·같은 쓰기
    {
        MemoryPack again;
        again.add(AssetType::STAGE, "written.yrstage", written.clone());
        CHECK(again.attach());
        Stage s;
        CHECK(s.loadSync(assets, "written.yrstage", reg));
        CHECK(s.nodeCount() == 7 && s.stats().expanded == 5 && s.failures() == 3);
        CHECK(s.write(reg) == written);
    }
    reap();
    // ---- 열쇠 없는 노드가 펼친 것은 찾지 못함(품기처럼 '#번호/'), 품은 노드의 경로("host/b")와 겹친 이름은 열쇠 없음
    {
        Stage s;
        CHECK(s.loadSync(assets, "expandnokey.yrstage", reg));
        CHECK(s.nodeCount() == 1 + 5 && s.stats().expanded == 5 && s.failures() == 3);
        CHECK(detail::EntityInternal::isEmpty(s.find(StageKey("/root"))) && detail::EntityInternal::isEmpty(s.find(StageKey("root"))));
    }
    reap();
    {
        Stage s;
        CHECK(s.loadSync(assets, "expandembed.yrstage", reg));
        CHECK(s.nodeCount() == 2 + 5 && s.stats().expanded == 5 && s.failures() == 4 && s.lastReason() == Stage::Reason::EXPAND_KEY);
        const Entity b = s.find(StageKey("host/b"));
        CHECK(!detail::EntityInternal::isEmpty(b) && !b.getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>());   // 품은 노드 그대로
        CHECK(!detail::EntityInternal::isEmpty(s.find(StageKey("host/root"))));
    }
    reap();
    // ---- 실패: 모델의 메시 하나를 못 받으면 그 부품만 빔(알림·실패 수·ASSET_FAILED), mesh 와 model 을 함께 주면 칸 오류, 관리자 없이는 NO_LOADER
    {
        Stage s;
        CHECK(s.loadSync(assets, "modelfail.yrstage", reg));
        CHECK(s.state() == Stage::State::READY && s.stats().partsDropped == 2 && s.lastReason() == Stage::Reason::BAD_VALUE);
        CHECK(s.failures() == 5);   // 빠진 부품 둘 + 둘 다 줌 + 칸 넘침(FLAT 마무리·EXPAND 아이)
        CHECK(!s.find(StageKey("broken")).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>());
        CHECK(!s.find(StageKey("missing")).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>());
        CHECK(ctx.stats().itemsRegistered == base.itemsRegistered);
    }
    reap();
    {
        Stage s;
        StageRecord rec = parseOk(R"({ "stage": 1, "nodes": [ { "key": "m", "parts": [ { "type": "RenderItem", "model": "models/m" } ] } ] })");
        CHECK(s.place(rec, reg) && s.stats().partsDropped == 1 && s.loadResult() == AssetLoadResult::NO_LOADER);
    }
    reap();
    CHECK(ctx.stats().items == base.items && ctx.stats().transforms == base.transforms);
    (void)scene;
}

static void testRegistry(StageSceneContext& ctx) {
    StageRegistry r;
    CHECK(ctx.registerParts<TestMaterial>(r));
    CHECK(r.find("Transform") && r.find("RenderItem") && r.find("Light") && r.find("Occluder") && r.find("Camera"));
    CHECK(r.find<StageLight>() == r.find("Light") && r.find("Light")->context == &ctx);
    CHECK(!ctx.registerParts<TestMaterial>(r));   // 이미 있음
    StageSceneContext other(nullptr);
    StageRegistry r2;
    CHECK(other.registerParts<TestMaterial>(r2));
    // 씬 없는 맥락: 풀만 쓰고 등록하지 않음
    {
        Stage s;
        StageRecord rec = parseOk(R"({ "stage": 1, "nodes": [ { "parts": [ { "type": "RenderItem", "mesh": "yr:box 1 1 1" }, { "type": "Light" } ] } ] })");
        CHECK(s.place(rec, r2) && s.failures() == 0);
        CHECK(other.stats().items == 1 && other.stats().itemsRegistered == 0 && other.stats().lights == 1 && other.stats().lightsRegistered == 0);
    }
    reap();
    CHECK(other.stats().items == 0);
    // 장을 내리고 수거 전에 맥락을 없애도 됨(풀은 남은 컴포넌트가 쥠 — ASan 판이 해제 뒤 사용을 봄)
    {
        const int disposed = g_fakeMeshDisposed;
        auto early = makeUnique<StageSceneContext>(nullptr);
        StageRegistry r3;
        CHECK(early->registerParts<TestMaterial>(r3));
        auto s = makeUnique<Stage>();
        StageRecord rec = parseOk(R"({ "stage": 1, "nodes": [ { "parts": [ { "type": "RenderItem", "mesh": "yr:box 4 4 4" } ] },
                                                         { "parts": [ { "type": "Transform" } ] }, { "parts": [ { "type": "Light" } ] },
                                                         { "parts": [ { "type": "Occluder" } ] } ] })");
        CHECK(s->place(rec, r3) && s->failures() == 0);
        s.reset();
        early.reset();
        CHECK(g_fakeMeshDisposed == disposed);   // 항목이 아직 메시를 쥠
        reap();
        CHECK(g_fakeMeshDisposed == disposed + 1);
    }
}

// 편집 표식(툴): mesh·model 이 다 빈 RenderItem 은 마무리 실패가 아니고 씬에 등록하지 않음. 다른 데이터 오류는 그대로 셈(알림만 LOGWARN).
static void testEditingEmptyItem() {
    Scene3D<> scene;
    StageSceneContext ctx(&scene);
    StageRegistry reg;
    reg.setEditing(true);   // 맥락이 registerParts 때 표식을 기억
    CHECK(ctx.registerParts<TestMaterial>(reg));
    StageRecord r = parseOk(R"({ "stage": 1, "nodes": [
        { "key": "e", "parts": [ { "type": "Transform" }, { "type": "RenderItem" } ] },
        { "key": "b", "parts": [ { "type": "RenderItem", "boundsMin": [0, 0, 0], "boundsMax": [1, 1, 1] } ] },
        { "key": "f", "parts": [ { "type": "RenderItem", "mesh": "yr:box 1 1 1" } ] },
        { "key": "l", "parts": [ { "type": "Light", "intensity": -1 } ] }
    ] })");
    {
        Stage s;
        CHECK(s.place(r, reg));
        CHECK(s.failures() == 1);   // 세기만(빈 RenderItem 둘은 오류 아님)
        CHECK(ctx.stats().items == 3 && ctx.stats().itemsRegistered == 1);   // f 만 씬에
        const auto e = s.find(StageKey("e")).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
        CHECK(e && e->item && !e->mesh && !e->shape);
        // 편집 표식이 꺼진 맥락이면 같은 기록에서 빈 RenderItem 이 마무리 실패(게임 — testFieldErrors 의 e)
    }
    reap();
    CHECK(ctx.stats().items == 0);
}

// 놓을 때만 듣는 칸(reinsertOnEdit): 편집 setField 가 노드를 다시 놓음 — 등록된 항목·빛의 motion, 경계·범위가 바로 반영되고 등록이 유지됨
static void testReplaceFields() {
    Scene3D<> scene;
    StageSceneContext ctx(&scene);
    StageRegistry reg;
    reg.setEditing(true);
    CHECK(ctx.registerParts<TestMaterial>(reg));
    StageRecord r = parseOk(R"({ "stage": 1, "nodes": [
        { "key": "f", "parts": [ { "type": "Transform" }, { "type": "RenderItem", "mesh": "yr:box 1 1 1" } ] },
        { "key": "l", "parts": [ { "type": "Light", "kind": "POINT" } ] }
    ] })");
    {
        Stage s;
        CHECK(s.place(r, reg));
        CHECK(ctx.stats().itemsRegistered == 1 && ctx.stats().lightsRegistered == 1);
        uint32_t f = Stage::NONE, l = Stage::NONE;
        for (uint32_t i = 0; i < s.nodeSlots(); ++i) {
            if (s.nodeView(i).path == "f") { f = i; }
            if (s.nodeView(i).path == "l") { l = i; }
        }
        StageValue v;
        v.kind = StageValue::Kind::STRING;
        v.text = "DYNAMIC";
        CHECK(s.setField(f, "RenderItem", "motion", v, reg, nullptr));
        CHECK(s.setField(l, "Light", "motion", v, reg, nullptr));
        const auto fi = s.find(StageKey("f")).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
        const auto li = s.find(StageKey("l")).getComponent<StageLight, NEVER, 0, Reap::MarkCompact>();
        CHECK(fi && fi->item->getMotion() == SceneMotion::DYNAMIC && li && li->light->getMotion() == SceneMotion::DYNAMIC);
        reap();
        CHECK(ctx.stats().itemsRegistered == 1 && ctx.stats().lightsRegistered == 1);   // 옛 것은 빠지고 새 것이 등록
        // 경계: 마무리 훅이 넣으므로 다시 놓아야 반영
        StageValue b;
        b.kind = StageValue::Kind::NUMBERS;
        b.count = 3;
        b.numbers[0] = -2; b.numbers[1] = -3; b.numbers[2] = -4;
        uint32_t f2 = Stage::NONE;
        for (uint32_t i = 0; i < s.nodeSlots(); ++i) { if (s.nodeView(i).path == "f") { f2 = i; } }
        CHECK(s.setField(f2, "RenderItem", "boundsMin", b, reg, nullptr));
        const auto fb = s.find(StageKey("f")).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
        CHECK(fb && fb->item->getLocalAABB().min.x == -2.0f && fb->item->getLocalAABB().min.z == -4.0f);
        CHECK(fb && fb->item->getMotion() == SceneMotion::DYNAMIC);   // 앞 편집이 남음
        // 틀린 값(모르는 enum 이름)은 실패하고 앞 값으로 돌아옴
        StageValue bad;
        bad.kind = StageValue::Kind::STRING;
        bad.text = "SLOW";
        uint32_t f3 = Stage::NONE;
        for (uint32_t i = 0; i < s.nodeSlots(); ++i) { if (s.nodeView(i).path == "f") { f3 = i; } }
        CHECK(!s.setField(f3, "RenderItem", "motion", bad, reg, nullptr));
        const auto fc = s.find(StageKey("f")).getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
        CHECK(fc && fc->item->getMotion() == SceneMotion::DYNAMIC);
    }
    reap();
    CHECK(ctx.stats().items == 0 && ctx.stats().lights == 0);
}

// ---------------------------------------------------------------- Animator(spec-58 AN3)

/// 손 .yranim: 채널 (대상 이름, 노드 번호, 경로, 키 시각 ns, 값) — 보간은 LINEAR, 사건 하나.
struct AnimChanSpec { const char* target; uint32_t node; AnimPath path; Array<uint64_t> times; Array<float> values; };
static String handClip(uint64_t length, const Array<AnimChanSpec>& chans, uint64_t eventAt, const char* eventName) {
    String strings;
    auto add = [&](const char* s, uint32_t* off, uint32_t* len) { *off = uint32_t(strings.size()); *len = uint32_t(std::strlen(s)); strings += s; };
    Array<AnimFileChannel> fc;
    Array<AnimFileTime> ft;
    Array<float> fv;
    for (const AnimChanSpec& c : chans) {
        AnimFileChannel f{};
        add(c.target, &f.targetNameOffset, &f.targetNameLength);
        f.targetId = animNameId(c.target, uint32_t(std::strlen(c.target)));
        f.targetNode = c.node; f.path = uint32_t(c.path); f.interp = uint32_t(AnimInterp::LINEAR);
        f.keyCount = uint32_t(c.times.size()); f.firstTime = uint32_t(ft.size()); f.firstValue = uint32_t(fv.size());
        for (uint64_t t : c.times) { ft.pushBack(AnimFileTime{ uint32_t(t), uint32_t(t >> 32) }); }
        for (float v : c.values) { fv.pushBack(v); }
        fc.pushBack(f);
    }
    AnimFileEvent fe{};
    fe.time = AnimFileTime{ uint32_t(eventAt), uint32_t(eventAt >> 32) };
    fe.id = animNameId(eventName, uint32_t(std::strlen(eventName)));
    add(eventName, &fe.nameOffset, &fe.nameLength);
    AnimFileHeader h{};
    h.magic = ANIM_FILE_MAGIC; h.version = ANIM_FILE_VERSION;
    h.length = AnimFileTime{ uint32_t(length), uint32_t(length >> 32) };
    h.loop = uint32_t(AnimLoop::REPEAT);
    h.channelCount = uint32_t(fc.size()); h.eventCount = 1; h.timeCount = uint32_t(ft.size()); h.valueCount = uint32_t(fv.size());
    add("walk", &h.nameOffset, &h.nameLength);
    h.stringBytes = uint32_t(strings.size());
    String out;
    out.append(reinterpret_cast<const char*>(&h), sizeof(h));
    out.append(reinterpret_cast<const char*>(fc.data()), fc.size() * sizeof(AnimFileChannel));
    out.append(reinterpret_cast<const char*>(&fe), sizeof(fe));
    out.append(reinterpret_cast<const char*>(ft.data()), ft.size() * sizeof(AnimFileTime));
    out.append(reinterpret_cast<const char*>(fv.data()), fv.size() * sizeof(float));
    out += strings;
    while (out.size() % 4) { out.pushBack('\0'); }
    return out;
}

/// 모델 models/m(root·a·b·a·"")에 거는 클립: root 이동 (0,1,0)→(4,1,0), b 회전 항등→Y 90°, 겹친 a(노드 3, 번호로) 크기 0.5→1.5. 길이 1 초.
static String walkClip() {
    const float s = 0.70710678f;
    Array<AnimChanSpec> ch;
    Array<uint64_t> t01; t01.pushBack(0); t01.pushBack(1000000000ull);
    Array<float> v0; for (float x : { 0.0f, 1.0f, 0.0f, 4.0f, 1.0f, 0.0f }) { v0.pushBack(x); }
    Array<float> v1; for (float x : { 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, s, 0.0f, s }) { v1.pushBack(x); }
    Array<float> v2; for (float x : { 0.5f, 0.5f, 0.5f, 1.5f, 1.5f, 1.5f }) { v2.pushBack(x); }
    ch.pushBack(AnimChanSpec{ "root", 0, AnimPath::TRANSLATION, t01.clone(), static_cast<Array<float>&&>(v0) });
    ch.pushBack(AnimChanSpec{ "b", 2, AnimPath::ROTATION, t01.clone(), static_cast<Array<float>&&>(v1) });
    ch.pushBack(AnimChanSpec{ "a", 3, AnimPath::SCALE, t01.clone(), static_cast<Array<float>&&>(v2) });
    return handClip(1000000000ull, ch, 500000000ull, "step");
}

static bool localIsPose(const Transform3D<>& t, const AnimPlayer& p, uint32_t n) {
    const vec3 a = t.getLocalPosition(), c = t.getLocalScale();
    const quat b = t.getLocalRotation();
    const float* T = p.poseTranslation().data() + n * 3;
    const float* R = p.poseRotation().data() + n * 4;
    const float* S = p.poseScale().data() + n * 3;
    return a.x == T[0] && a.y == T[1] && a.z == T[2] && b.x == R[0] && b.y == R[1] && b.z == R[2] && b.w == R[3] && c.x == S[0] && c.y == S[1] && c.z == S[2];
}

static void testAnimator(AssetManager& assets, const StageRegistry& reg, StageSceneContext& ctx) {
    AssetRef<ModelAsset> model;
    {
        AssetReceipt<ModelAsset> rc;
        assets.order<ModelAsset>("models/m", &rc);
        assets.wait(rc.order());
        model = rc.ref();
    }
    CHECK(model);
    if (!model) { return; }
    {
        Stage s;
        CHECK(s.loadSync(assets, "anim.yrstage", reg));
        CHECK(s.state() == Stage::State::READY);
        const Entity e = s.find(StageKey("flat"));
        const auto r = e.getComponent<StageRenderItem, NEVER, 0, Reap::MarkCompact>();
        auto an = e.getComponent<Animator3D, 0, ANIMATOR3D_PRIORITY, Reap::MarkCompact>();
        CHECK(r && an && r->inner.size() == 5);
        if (!r || !an || r->inner.size() != 5) { return; }
        CHECK(an->rig() && an->rig()->nodeCount() == 5 && an->clip && an->player.boundChannels() == 3 && an->animatedNodeCount() == 3);
        CHECK(an->player.exposedCount() == 1 && an->player.exposedNode(0) == 2);   // expose "b:rw"
        CHECK(an->attachPoint("b") == r->inner[2] && an->attachPoint("a") == nullptr && an->attachPoint("zz") == nullptr);
        // 놓은 직후(시각 0): root 이동 = 첫 키, 닿지 않는 a(노드 1)는 모델 값
        CHECK(near(r->inner[0]->getLocalPosition().x, 0.0f) && near(r->inner[0]->getLocalPosition().y, 1.0f));
        CHECK(near(r->inner[1]->getLocalPosition().x, 1.0f) && near(r->inner[1]->getLocalScale().x, 1.0f));
        // 프레임 몇 번(Manager 길): 안쪽 Transform 지역 = 재생기 자세(비트까지), 시각에 맞는 값
        bool same = true, sawStep = false;
        for (int i = 0; i < 6; ++i) {
            Updator::update(Duration::ms(100));
            an = e.getComponent<Animator3D, 0, ANIMATOR3D_PRIORITY, Reap::MarkCompact>();
            for (uint32_t n : { 0u, 2u, 3u }) { same = same && localIsPose(*r->inner[n], an->player, n); }
            for (const TimelineHit& h : an->player.time().hits()) { if (h.kind == TimelineHit::Kind::EVENT && h.id == timelineId("step")) { sawStep = true; } }
        }
        CHECK(same);
        CHECK(sawStep);
        const float tSec = float(double(an->player.time().time()) * 1e-9);
        CHECK(tSec > 0.0f && near(r->inner[0]->getLocalPosition().x, 4.0f * tSec));
        CHECK(near(r->inner[3]->getLocalScale().x, 0.5f + tSec));
        CHECK(near(r->inner[1]->getLocalPosition().x, 1.0f) && near(r->inner[1]->getLocalScale().x, 1.0f));   // 닿지 않음
        // 전역: 노드 Transform(5,0,0) 밑 b 의 전역 위치 = 5 + 재생기 모델 행렬의 이동(노드 Transform 은 회전·크기 없음)
        {
            const vec3 g = r->inner[2]->getGlobalPosition();
            const float* m = an->player.nodeMatrix(2);
            CHECK(std::fabs(g.x - (5.0f + m[3])) < 1e-4f && std::fabs(g.y - m[7]) < 1e-4f && std::fabs(g.z - m[11]) < 1e-4f);
        }
        // 열린 쓰기(rw): b 회전을 항등으로 덮어쓰면 Transform 까지
        AnimJointValue v = an->player.read(0);
        v.rotation[0] = 0; v.rotation[1] = 0; v.rotation[2] = 0; v.rotation[3] = 1;
        CHECK(an->player.write(0, v, AnimPlayer::WRITE_ROTATION));
        Updator::update(Duration::ms(50));
        an = e.getComponent<Animator3D, 0, ANIMATOR3D_PRIORITY, Reap::MarkCompact>();
        CHECK(r->inner[2]->getLocalRotation().w == 1.0f && r->inner[2]->getLocalRotation().y == 0.0f);
        CHECK(an->player.read(0).rotation[1] != 0.0f);   // read 는 샘플 값
        // 코드 길: 손 사슬에 bind 하면 같은 dt 열로 같은 지역 값
        {
            UniquePtr<Transform3D<>[]> hand;
            handChain(*model, nullptr, &hand);
            Array<Transform3D<>*> targets;
            for (uint32_t i = 0; i < 5; ++i) { targets.pushBack(&hand[i]); }
            Animator3D a;
            CHECK(a.bind(*model, targets));
            a.setClip(an->clip.get(), AnimLoop::REPEAT);
            a.start();
            a.apply();
            bool ok = true;
            AnimPlayer ref;
            ref.setRig(a.rig());
            ref.setClip(an->clip.get(), AnimLoop::REPEAT);
            ref.time().play();
            for (uint64_t dt : { 130000000ull, 270000000ull, 900000000ull }) {
                a.update(dt, Entity());
                ref.update(dt);
                for (uint32_t n : { 0u, 2u, 3u }) { ok = ok && localIsPose(hand[n], ref, n); }
            }
            CHECK(ok);
            CHECK(!a.bind(*model, Array<Transform3D<>*>()));   // 대상 수가 다름
        }
        // 이어 붙지 못한 Animator: RenderItem 없음·EXPAND 는 리그가 없음(장은 READY)
        const auto lone = s.find(StageKey("lone")).getComponent<Animator3D, 0, ANIMATOR3D_PRIORITY, Reap::MarkCompact>();
        const auto ex = s.find(StageKey("ex")).getComponent<Animator3D, 0, ANIMATOR3D_PRIORITY, Reap::MarkCompact>();
        CHECK(lone && !lone->rig() && ex && !ex->rig());
        // write: 칸 그대로
        const String w = s.write(reg);
        CHECK(w.find("\"clip\": \"anims/walk\"") != String::NPOS && w.find("\"expose\": \"b:rw\"") != String::NPOS && w.find("\"loop\": \"REPEAT\"") != String::NPOS);
    }
    reap();
}

int main() {
    MemoryPack pack;
    pack.add(AssetType::STAGE, "scene.yrstage", SCENE);
    pack.add(AssetType::STAGE, "fails.yrstage", FAILS);
    pack.add(AssetType::STAGE, "async.yrstage", R"({ "stage": 1, "nodes": [ { "key": "q", "parts": [
        { "type": "RenderItem", "mesh": "yr:quad 1 1", "material": "mats/blue" } ] } ] })");
    pack.add(AssetType::STAGE, "async2.yrstage", R"({ "stage": 1, "nodes": [ { "key": "q", "parts": [
        { "type": "RenderItem", "mesh": "yr:quad 1 1", "material": "mats/green" } ] } ] })");
    pack.add(AssetType::STAGE, "flat.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "flat", "parts": [ { "type": "Transform", "position": [5, 0, 0] },
                                    { "type": "RenderItem", "model": "models/m", "motion": "SEMI" } ] },
        { "key": "again", "parts": [ { "type": "RenderItem", "model": "models/m", "form": "FLAT" } ] } ] })");
    pack.add(AssetType::STAGE, "expand.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "host", "parts": [ { "type": "RenderItem", "model": "models/m", "form": "EXPAND", "motion": "SEMI" }, { "type": "Transform", "position": [0, 0, 7] } ] },
        { "key": "look", "parts": [ { "type": "RenderItem", "mesh": "yr:box 1 1 1" } ] } ] })");
    pack.add(AssetType::STAGE, "expandnokey.yrstage", R"({ "stage": 1, "nodes": [
        { "parts": [ { "type": "RenderItem", "model": "models/m", "form": "EXPAND" } ] } ] })");
    pack.add(AssetType::STAGE, "expandembed.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "host", "embed": "inner.yrstage", "parts": [ { "type": "RenderItem", "model": "models/m", "form": "EXPAND" } ] } ] })");
    pack.add(AssetType::STAGE, "inner.yrstage", R"({ "stage": 1, "nodes": [ { "key": "b" } ] })");
    pack.add(AssetType::STAGE, "modelfail.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "broken", "parts": [ { "type": "RenderItem", "model": "models/broken" } ] },
        { "key": "missing", "parts": [ { "type": "RenderItem", "model": "models/none" } ] },
        { "key": "both", "parts": [ { "type": "RenderItem", "model": "models/m", "mesh": "yr:box 1 1 1" } ] },
        { "key": "short", "parts": [ { "type": "RenderItem", "model": "models/short" } ] },
        { "key": "shortx", "parts": [ { "type": "RenderItem", "model": "models/short", "form": "EXPAND" } ] } ] })");
    pack.add(AssetType::STAGE, "anim.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "flat", "parts": [ { "type": "Transform", "position": [5, 0, 0] },
                                    { "type": "Animator", "clip": "anims/walk", "loop": "REPEAT", "expose": "b:rw" },
                                    { "type": "RenderItem", "model": "models/m", "motion": "DYNAMIC" } ] },
        { "key": "lone", "parts": [ { "type": "Animator", "clip": "anims/walk" } ] },
        { "key": "ex", "parts": [ { "type": "RenderItem", "model": "models/m", "form": "EXPAND" }, { "type": "Animator", "clip": "anims/walk" } ] } ] })");
    pack.add(AssetType::ANIM_CLIP, "anims/walk", walkClip());
    pack.add(AssetType::MODEL, "models/m", sampleModel("meshes/tri", "meshes/two"));
    pack.add(AssetType::MODEL, "models/broken", sampleModel("meshes/tri", "meshes/none"));
    // 메시의 부분 칸(둘)이 모델이 준 칸 수(하나)를 넘음
    pack.add(AssetType::MODEL, "models/short", cpuModel({ { "meshes/two", 1 } }, { "mats/red" },
                                                        { { "n", MODEL_FILE_NONE, 0, { 0, 0, 0 }, { 0, 0, 0, 1 }, { 1, 1, 1 } } }));
    pack.add(AssetType::MESH, "meshes/two", cpuMeshParts(2));
    pack.add(AssetType::MESH, "meshes/tri", cpuMesh());
    pack.add(AssetType::MATERIAL, "mats/floor", "floor");
    pack.add(AssetType::MATERIAL, "mats/red", "red");
    pack.add(AssetType::MATERIAL, "mats/blue", "blue");
    pack.add(AssetType::MATERIAL, "mats/green", "green");
    pack.add(AssetType::MATERIAL, "mats/bad", "bad");
    if (!pack.attach()) {
        std::printf("FAIL: attach pack\n");
        return 1;
    }

    testShapeBytes();
    testEditingEmptyItem();
    testReplaceFields();
    {
        Scene3D<> scene;
        StageSceneContext ctx(&scene);
        StageRegistry reg;
        CHECK(ctx.registerParts<TestMaterial>(reg));
        CHECK(Animator3D::registerPart(reg));
        {
            AssetManager assets(2);
            assets.addLoader<StageRecord>();
            assets.addLoader<MeshAsset>();
            assets.addLoader<TestMaterial>();
            assets.addLoader<ModelAsset>();
            assets.addLoader<AnimClipAsset>();
            testRegistry(ctx);
            testPlaceAndUnload(assets, reg, ctx, scene);
            testAssetFailures(assets, reg, ctx);
            testFieldErrors(reg, ctx);
            testRoundtrip(reg, ctx);
            testAsync(assets, reg, ctx);
            testModel(assets, reg, ctx, scene);
            testAnimator(assets, reg, ctx);
        }
        reap();
        CHECK(ctx.stats().transforms == 0 && ctx.stats().items == 0);
    }
    // 맥락이 사라지면 도형 메시도 놓임
    CHECK(g_fakeMeshCreated == g_fakeMeshDisposed);

    std::printf("%s: %d checks, %d failed (scene)\n", g_failed ? "FAILED" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
