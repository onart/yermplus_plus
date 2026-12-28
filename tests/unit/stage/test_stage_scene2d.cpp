// 초기화의 장 2D 빌트인 부품(spec-53 J2D-1·J2D-2) CPU 단위 시험. tests/unit/stage/build.bat 이 test_stage_scene 과 함께 빌드합니다.
//   .yrmat2d 읽기·거절·빌트인 경로, Transform2D 칸 왕복(write → 다시 놓기, 한 바퀴 넘는 회전), 부모 규칙(같은 차원만, 2D 밑 3D·3D 밑 2D 는
//   뿌리), 2D·3D 섞인 장 왕복, 칸 오류, 머티리얼 칸(빈 칸 = 종류 기본·빌트인·애셋·종류 다름·모르는 빌트인), (머티리얼, 대상) 짝 캐시
//   공유·풀림·파이프라인 없음·생성 실패, Material2DRef 이동.
//   J2D-2: 그리기 부품 여덟과 Camera2D — 칸 값이 엔진 값(스프라이트·9-slice·도형·선·다각형·글자 페이지·타일 층·리그)으로 옮겨지는지,
//   머티리얼 짝 나눔(띠는 노드마다), 읽기 → 쓰기 → 다시 놓기 왕복, 칸 오류, 편집 표식의 빈 부품, 카메라 따라가기.
//   J2D-6: 블록 장면을 장 파일로 옮기며 더한 칸 — Sprite·NineSlice angle, Shape center·angle, TileMap animate, Mask2D filter,
//          Transform2D direction(단위 복소수 그대로, 쓴 글의 rotation 과 함께 다시 읽어도 기억한 각 그대로)
//   J2D-4: .yrmat2d 빛 텍스처·custom 키, 공통 칸 scissor(항목·타일맵 렌더러)·mask(그 부품만의 머티리얼에 사상), Mask2D·Light2D·Lighting2D
//   칸 값과 오류, 커스텀 형식(registerParts<M> — 받는 부품·거절 부품, 형식 없으면 오류).
// GPU 가 없으므로 그래픽스 앞면은 fake_gfx.cpp, 2D 머티리얼 멤버 함수는 fake_sprite.cpp, 묶음·렌더러·텍스처·글꼴은 fake_draw2d.cpp 의
// 가짜입니다(그림은 GPU 블록 stage2d 가 봄).

#include "../../../src/scene/yr_stage_scene.h"
#include "../../../src/scene/yr_stage_scene2d.h"
#include "../../../src/scene/yr_shape2d.h"
#include "../../../src/font/yr_glyph_run.h"
#include "../../../src/core/yr_pack_format.h"
#include "../../../src/core/yr_update.h"
#include "../../../src/platform/yr_file.h"
#include "../../../src/core/yr_texture_asset.h"
#include "../../../src/font/yr_font_asset.h"
#include "fake_draw2d.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "../../../src/core/yr_array.h"
#include "../../../src/core/yr_string.h"

using namespace yr;

namespace yr {
    extern int g_fake2dCreated;
    extern bool g_fake2dFail;
}

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

// ---------------------------------------------------------------- 3D 맥락용 시험 머티리얼(섞인 장)

struct TestMaterial : Material {};

namespace yr {
    template<> struct AssetLoader<TestMaterial> {
        static constexpr AssetType TYPE = AssetType::MATERIAL;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = String;
        static bool dependencies(const Array<uint8_t>&, Array<AssetId>*, uint32_t*) { return true; }
        static bool decode(Array<uint8_t>&&, Staged*, uint32_t*) { return true; }
        template<bool MT> static bool create(Staged&&, const detail::AssetDepsOf<MT>&, TestMaterial*, uint32_t*) { return true; }
    };
}

// ---------------------------------------------------------------- 메모리 팩(test_stage_scene.cpp 와 같은 꼴)

class MemoryPack {
public:
    void add(AssetType type, const char* path, String bytes) { files.pushBack({ type, path, std::move(bytes) }); }
    bool attach() {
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

static Transform2D<>* t2(const Stage& s, const char* key) {
    const auto t = s.find(StageKey(key)).getComponent<StageTransform2D, NEVER, 0, Reap::MarkCompact>();
    return t ? t->transform : nullptr;
}
static Transform3D<>* t3(const Stage& s, const char* key) {
    const auto t = s.find(StageKey(key)).getComponent<StageTransform, NEVER, 0, Reap::MarkCompact>();
    return t ? t->transform : nullptr;
}

// ---------------------------------------------------------------- 시험 그리기 부품(머티리얼 칸·짝 캐시)

// 대상은 번호로: 텍스처·글꼴·owner 0 은 없음, 1·2 는 아래 표.
static Texture g_textures[3];
alignas(16) static unsigned char g_fontBytes[3][16];
static int g_owners[3];

struct TestDraw {
    StageMaterial2D material;
    Material2DKind kind = Material2DKind::SPRITE;
    uint32_t texture = 0;
    uint32_t font = 0;
    uint32_t page = 0;
    uint32_t owner = 0;
};

static bool registerTestDraw(StageRegistry& reg, StageScene2DContext& ctx) {
    StageRegistry::Part p;
    p.name = "TestDraw";
    p.typeId = typeId<TestDraw>();
    p.context = &ctx;
    p.fields.pushBack(StageScene2DContext::materialField<TestDraw, &TestDraw::material>());
    p.fields.pushBack(StageRegistry::enumField<&TestDraw::kind>("kind", {
        { "SPRITE", int64_t(Material2DKind::SPRITE) }, { "NINE_SLICE", int64_t(Material2DKind::NINE_SLICE) },
        { "SHAPE", int64_t(Material2DKind::SHAPE) }, { "POLYLINE", int64_t(Material2DKind::POLYLINE) },
        { "POLYGON", int64_t(Material2DKind::POLYGON) }, { "TILE", int64_t(Material2DKind::TILE) }, { "TEXT", int64_t(Material2DKind::TEXT) } }));
    p.fields.pushBack(StageRegistry::field<&TestDraw::texture>("texture"));
    p.fields.pushBack(StageRegistry::field<&TestDraw::font>("font"));
    p.fields.pushBack(StageRegistry::field<&TestDraw::page>("page"));
    p.fields.pushBack(StageRegistry::field<&TestDraw::owner>("owner"));
    p.add = +[](void*, const Entity& e) -> void* { return e.addComponent<TestDraw, NEVER, 0, Reap::MarkCompact>().operator->(); };
    p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<TestDraw, NEVER, 0, Reap::MarkCompact>().operator->(); };
    p.finish = +[](void* c, void* part, const Entity&, const Entity&) -> bool {
        TestDraw& d = *static_cast<TestDraw*>(part);
        if (d.texture > 2 || d.font > 2 || d.owner > 2) { return false; }
        Material2DTarget t;
        t.texture = d.texture ? &g_textures[d.texture] : nullptr;
        t.font = d.font ? reinterpret_cast<const Font*>(g_fontBytes[d.font]) : nullptr;
        t.page = d.page;
        t.owner = d.owner ? &g_owners[d.owner] : nullptr;
        return static_cast<StageScene2DContext*>(c)->acquireMaterial(d.kind, d.material, t);
    };
    return reg.registerPart(std::move(p));
}

static const TestDraw* draw(const Stage& s, const char* key) {
    return s.find(StageKey(key)).getComponent<TestDraw, NEVER, 0, Reap::MarkCompact>().operator->();
}

// ---------------------------------------------------------------- .yrmat2d

static Material2DAsset::Result parseMat(const char* text, Material2DAsset* out = nullptr, uint32_t* line = nullptr) {
    Material2DAsset a;
    const Material2DAsset::Result r = Material2DAsset::parse(text, std::strlen(text), &a, line);
    if (out) { *out = std::move(a); }
    return r;
}

static void testMaterialAsset() {
    using R = Material2DAsset::Result;
    Material2DAsset a;
    CHECK(parseMat(R"({ "kind": "sprite" })", &a) == R::OK);
    CHECK(a.kind == Material2DKind::SPRITE && a.mode == SpriteMode::BLENDED && a.color.x == 1.0f && a.color.w == 1.0f && !a.snapSet);
    CHECK(parseMat(R"({ "kind": "tile", "mode": "LIT", "color": [0.5, 0.25, 1, 0.75], "height": 3, "heightScale": 2, "specular": [0.25, 0.5] })", &a) == R::OK);
    CHECK(a.kind == Material2DKind::TILE && a.mode == SpriteMode::LIT && a.color.y == 0.25f && a.color.w == 0.75f);
    CHECK(a.height == 3.0f && a.heightScale == 2.0f && a.roughness == 0.25f && a.specularIntensity == 0.5f);
    CHECK(parseMat(R"({ "kind": "shape", "mode": "LIT", "height": -2 })", &a) == R::OK && a.kind == Material2DKind::SHAPE && a.height == -2.0f);
    CHECK(parseMat(R"({ "kind": "text", "snap": false })", &a) == R::OK && a.kind == Material2DKind::TEXT && a.snapSet && !a.snap);
    CHECK(parseMat(R"({ "kind": "nineslice", "mode": "SOLID" })", &a) == R::OK && a.kind == Material2DKind::NINE_SLICE && a.mode == SpriteMode::SOLID);
    CHECK(parseMat(R"({ "kind": "polyline" })") == R::OK && parseMat(R"({ "kind": "polygon", "mode": "LIT" })") == R::OK);

    // 거절: 문법(줄)·모르는 칸·종류·모드·값·쓰이지 않는 칸
    uint32_t line = 0;
    CHECK(parseMat("{\n \"kind\": \"sprite\",\n }", &a, &line) == R::JSON && line == 3);
    CHECK(a.kind == Material2DKind::SPRITE && a.color.x == 1.0f);   // 실패면 기본값
    CHECK(parseMat("[1]") == R::NOT_OBJECT);
    CHECK(parseMat(R"({ "kind": "sprite", "texture": "a" })") == R::NOT_OBJECT);
    CHECK(parseMat(R"({ "mode": "BLENDED" })") == R::BAD_KIND);
    CHECK(parseMat(R"({ "kind": "Sprite" })") == R::BAD_KIND);
    CHECK(parseMat(R"({ "kind": 1 })") == R::BAD_KIND);
    CHECK(parseMat(R"({ "kind": "sprite", "mode": "blended" })") == R::BAD_MODE);
    CHECK(parseMat(R"({ "kind": "sprite", "mode": 2 })") == R::BAD_MODE);
    CHECK(parseMat(R"({ "kind": "shape", "mode": "SOLID" })") == R::BAD_MODE);
    CHECK(parseMat(R"({ "kind": "text", "mode": "LIT" })") == R::BAD_MODE);
    CHECK(parseMat(R"({ "kind": "polyline", "mode": "SOLID" })") == R::BAD_MODE);
    CHECK(parseMat(R"({ "kind": "sprite", "color": [1, 1, 1] })") == R::BAD_VALUE);
    CHECK(parseMat(R"({ "kind": "sprite", "color": [1, 1, "a", 1] })") == R::BAD_VALUE);
    CHECK(parseMat(R"({ "kind": "sprite", "color": [1, 1, 1e39, 1] })") == R::BAD_VALUE);
    CHECK(parseMat(R"({ "kind": "sprite", "height": 1 })") == R::BAD_VALUE);                  // LIT 아님
    CHECK(parseMat(R"({ "kind": "sprite", "mode": "LIT", "height": "a" })") == R::BAD_VALUE);
    CHECK(parseMat(R"({ "kind": "shape", "mode": "LIT", "heightScale": 2 })") == R::BAD_VALUE);  // 도형은 배율 없음
    CHECK(parseMat(R"({ "kind": "sprite", "mode": "LIT", "specular": [0.5, 1.5] })") == R::BAD_VALUE);
    CHECK(parseMat(R"({ "kind": "sprite", "mode": "LIT", "specular": [-0.1, 0.5] })") == R::BAD_VALUE);
    CHECK(parseMat(R"({ "kind": "sprite", "mode": "LIT", "specular": [0.5] })") == R::BAD_VALUE);
    CHECK(parseMat(R"({ "kind": "sprite", "mode": "BLENDED", "specular": [0.5, 0.5] })") == R::BAD_VALUE);
    CHECK(parseMat(R"({ "kind": "sprite", "snap": true })") == R::BAD_VALUE);
    CHECK(parseMat(R"({ "kind": "text", "snap": 1 })") == R::BAD_VALUE);

    // 빌트인: 되는 짝 모두·안 되는 짝·틀린 꼴
    const char* const kinds[] = { "sprite", "nineslice", "shape", "polyline", "polygon", "tile", "text" };
    const char* const modes[] = { "solid", "blended", "lit", "pma" };
    for (uint32_t k = 0; k < 7; ++k) {
        CHECK(std::strcmp(Material2DAsset::kindName(Material2DKind(k)), kinds[k]) == 0);
        const Material2DAsset* d = Material2DAsset::defaultFor(Material2DKind(k));
        CHECK(d && d->kind == Material2DKind(k) && d->mode == SpriteMode::BLENDED);
        for (uint32_t m = 0; m < 4; ++m) {
            char path[64];
            std::snprintf(path, sizeof(path), "yr:%s-%s", kinds[k], modes[m]);
            const Material2DAsset* b = Material2DAsset::builtin(path);
            const bool ok = Material2DAsset::supports(Material2DKind(k), SpriteMode(m));
            CHECK((b != nullptr) == ok);
            if (b) { CHECK(b->kind == Material2DKind(k) && b->mode == SpriteMode(m) && b->color.x == 1.0f && b == Material2DAsset::builtin(path)); }
        }
    }
    CHECK(Material2DAsset::builtin("yr:sprite-blended") == Material2DAsset::defaultFor(Material2DKind::SPRITE));
    CHECK(!Material2DAsset::supports(Material2DKind::TEXT, SpriteMode::SOLID) && !Material2DAsset::supports(Material2DKind::SHAPE, SpriteMode::SOLID));
    CHECK(!Material2DAsset::supports(Material2DKind(7), SpriteMode::BLENDED) && !Material2DAsset::supports(Material2DKind::SPRITE, SpriteMode(4)));
    CHECK(Material2DAsset::supports(Material2DKind::SPRITE, SpriteMode::PMA) && Material2DAsset::supports(Material2DKind::NINE_SLICE, SpriteMode::PMA) &&
          Material2DAsset::supports(Material2DKind::TILE, SpriteMode::PMA) && !Material2DAsset::supports(Material2DKind::SHAPE, SpriteMode::PMA) &&
          !Material2DAsset::supports(Material2DKind::TEXT, SpriteMode::PMA));
    CHECK(parseMat(R"({ "kind": "sprite", "mode": "PMA" })", &a) == R::OK && a.mode == SpriteMode::PMA && parseMat(R"({ "kind": "shape", "mode": "PMA" })") == R::BAD_MODE);
    CHECK(!Material2DAsset::defaultFor(Material2DKind(7)) && Material2DAsset::kindName(Material2DKind(7))[0] == 0);
    for (const char* bad : { "yr:sprite", "yr:sprite-", "yr:sprite-BLENDED", "yr:sprites-blended", "yr:-blended", "yr:", "sprite-blended",
                             "yr:sprite-blended ", "yr:sprite_blended", "yr:spriteblended" }) {
        CHECK(!Material2DAsset::builtin(bad));
    }

    // J2D-4 빛 텍스처: LIT 의 텍스처 종류만, 비지 않은 글자. 의존은 적은 것만(순서 법선·높이·정반사)
    CHECK(parseMat(R"({ "kind": "sprite", "mode": "LIT", "normalTexture": "t/n", "specularTexture": "t/s" })", &a) == R::OK);
    CHECK(a.lightPaths[0] == "t/n" && a.lightPaths[1].empty() && a.lightPaths[2] == "t/s" && a.hasLightTextures());
    {
        Array<AssetId> deps;
        a.dependencies(&deps);
        CHECK(deps.size() == 2 && deps[0].type == AssetType::TEXTURE && deps[0].path == "t/n" && deps[1].path == "t/s");
    }
    CHECK(parseMat(R"({ "kind": "tile", "mode": "LIT", "heightTexture": "t/h" })", &a) == R::OK && a.lightPaths[1] == "t/h");
    CHECK(parseMat(R"({ "kind": "nineslice", "mode": "LIT", "normalTexture": "t/n" })", &a) == R::OK && a.hasLightTextures());
    CHECK(parseMat(R"({ "kind": "sprite", "mode": "LIT" })", &a) == R::OK && !a.hasLightTextures());
    {
        Array<AssetId> deps;
        a.dependencies(&deps);
        CHECK(deps.empty());
    }
    CHECK(parseMat(R"({ "kind": "sprite", "normalTexture": "t/n" })") == R::BAD_VALUE);                    // LIT 아님
    CHECK(parseMat(R"({ "kind": "shape", "mode": "LIT", "normalTexture": "t/n" })") == R::BAD_VALUE);      // 텍스처 종류 아님
    CHECK(parseMat(R"({ "kind": "polygon", "mode": "LIT", "heightTexture": "t/h" })") == R::BAD_VALUE);
    CHECK(parseMat(R"({ "kind": "sprite", "mode": "LIT", "normalTexture": "" })") == R::BAD_VALUE);
    CHECK(parseMat(R"({ "kind": "sprite", "mode": "LIT", "specularTexture": 1 })") == R::BAD_VALUE);
    // custom: kind 와만, 비지 않은 글자
    CHECK(parseMat(R"({ "kind": "shape", "custom": "m/c.mat" })", &a) == R::OK && a.customPath == "m/c.mat" && a.kind == Material2DKind::SHAPE);
    {
        Array<AssetId> deps;
        a.dependencies(&deps);
        CHECK(deps.empty());   // 커스텀 애셋은 장 맥락이 주문(의존 아님)
    }
    CHECK(parseMat(R"({ "kind": "sprite", "custom": "" })") == R::BAD_VALUE);
    CHECK(parseMat(R"({ "kind": "sprite", "custom": 3 })") == R::BAD_VALUE);
    CHECK(parseMat(R"({ "kind": "sprite", "custom": "m/c.mat", "mode": "SOLID" })") == R::BAD_VALUE);
    CHECK(parseMat(R"({ "kind": "sprite", "custom": "m/c.mat", "color": [1, 1, 1, 1] })") == R::BAD_VALUE);
    CHECK(parseMat(R"({ "custom": "m/c.mat" })") == R::BAD_KIND);
}

// ---------------------------------------------------------------- Transform2D

static void testTransformRoundtrip(const StageRegistry& reg, StageScene2DContext& ctx) {
    const char* text = R"({ "stage": 1, "nodes": [
        { "key": "root", "parts": [ { "type": "Transform2D", "position": [10, 0], "rotation": 1.5707964, "scale": [2, 2] } ],
          "children": [
            { "key": "kid", "parts": [ { "type": "Transform2D", "position": [1, 0], "rotation": 7, "scale": [1, -3] } ] },
            { "key": "plain", "parts": [ { "type": "Transform2D" } ] }
          ] }
    ] })";
    // rotation 칸은 각도 힌트(J2D-3 — 인스펙터가 도로 보임), 나머지는 기본
    {
        const StageRegistry::Part* p = reg.find("Transform2D");
        CHECK(p && p->fields.size() == 4);
        for (size_t i = 0; p && i < p->fields.size(); ++i) {
            CHECK((p->fields[i].name == "rotation") == (p->fields[i].hint.kind == UiHintKind::ANGLE));
        }
    }
    StageRecord r = parseOk(text);
    String a, b;
    {
        Stage s;
        CHECK(s.place(r, reg) && s.failures() == 0);
        CHECK(ctx.stats().transforms == 3);
        Transform2D<>* kid = t2(s, "kid");
        CHECK(kid && kid->getLocalPosition().x == 1.0f && kid->getLocalScale().y == -3.0f);
        const complex rk = kid->getLocalRotation(), r7 = complex::rotation(7.0f);
        CHECK(rk.re == r7.re && rk.im == r7.im);
        const vec2 g = kid->getGlobalPosition();
        CHECK(near(g.x, 10.0f) && near(g.y, 2.0f));   // 부모 90° 회전·배율 2
        Transform2D<>* plain = t2(s, "plain");
        CHECK(plain && plain->getLocalRotation().re == 1.0f && plain->getLocalScale().x == 1.0f && near(plain->getGlobalPosition().x, 10.0f));
        a = s.write(reg);
        CHECK(a.find("\"rotation\": 7") != String::NPOS);   // 한 바퀴 넘는 값 그대로
        // 코드가 회전을 바꾸면 그 각(atan2)
        kid->setLocalRotation(complex::rotation(0.5f));
        const String changed = s.write(reg);
        CHECK(changed.find("\"rotation\": 7") == String::NPOS && changed.find("\"rotation\": 0.5") != String::NPOS);
        kid->setLocalRotation(complex::rotation(7.0f));
    }
    reap();
    CHECK(ctx.stats().transforms == 0);
    {
        StageRecord r2 = parseOk(a.cStr());
        Stage s;
        CHECK(s.place(r2, reg) && s.failures() == 0);
        b = s.write(reg);
        CHECK(t2(s, "kid") && near(t2(s, "kid")->getGlobalPosition().y, 2.0f));
    }
    CHECK(a == b);
    if (a != b) { std::printf("--- a\n%s--- b\n%s", a.cStr(), b.cStr()); }
    reap();
}

static void testParentRule(const StageRegistry& reg, StageScene2DContext& ctx2) {
    // 같은 차원 부모에만 잇고, 아니면 뿌리. 한 노드에 둘 다 있으면 아이는 저마다 같은 차원 쪽에.
    const char* text = R"({ "stage": 1, "nodes": [
        { "key": "a3", "parts": [ { "type": "Transform", "position": [5, 5, 5] } ], "children": [
            { "key": "b2", "parts": [ { "type": "Transform2D", "position": [1, 2] } ], "children": [
                { "key": "e2", "parts": [ { "type": "Transform2D", "position": [1, 0] } ] },
                { "key": "e3", "parts": [ { "type": "Transform", "position": [0, 0, 1] } ] } ] } ] },
        { "key": "a2", "parts": [ { "type": "Transform2D", "position": [10, 0] } ], "children": [
            { "key": "b3", "parts": [ { "type": "Transform", "position": [1, 0, 0] } ] } ] },
        { "key": "both", "parts": [ { "type": "Transform", "position": [100, 0, 0] }, { "type": "Transform2D", "position": [20, 0] } ], "children": [
            { "key": "c2", "parts": [ { "type": "Transform2D", "position": [1, 0] } ] },
            { "key": "c3", "parts": [ { "type": "Transform", "position": [1, 0, 0] } ] } ] },
        { "key": "bare", "children": [ { "key": "d2", "parts": [ { "type": "Transform2D", "position": [3, 0] } ] } ] }
    ] })";
    StageRecord r = parseOk(text);
    String a, b;
    {
        Stage s;
        CHECK(s.place(r, reg) && s.failures() == 0);
        CHECK(ctx2.stats().transforms == 6);
        CHECK(t2(s, "b2") && near(t2(s, "b2")->getGlobalPosition().x, 1.0f) && near(t2(s, "b2")->getGlobalPosition().y, 2.0f));   // 3D 밑 2D: 뿌리
        CHECK(t2(s, "e2") && near(t2(s, "e2")->getGlobalPosition().x, 2.0f) && near(t2(s, "e2")->getGlobalPosition().y, 2.0f));   // 2D 밑 2D
        CHECK(t3(s, "e3") && near(t3(s, "e3")->getGlobalPosition().z, 1.0f) && near(t3(s, "e3")->getGlobalPosition().x, 0.0f));   // 2D 밑 3D: 뿌리(할아버지 3D 를 찾지 않음)
        CHECK(t3(s, "b3") && near(t3(s, "b3")->getGlobalPosition().x, 1.0f));                                                      // 2D 밑 3D: 뿌리
        CHECK(t2(s, "c2") && near(t2(s, "c2")->getGlobalPosition().x, 21.0f));
        CHECK(t3(s, "c3") && near(t3(s, "c3")->getGlobalPosition().x, 101.0f));
        CHECK(t2(s, "d2") && near(t2(s, "d2")->getGlobalPosition().x, 3.0f));
        a = s.write(reg);
    }
    reap();
    {
        StageRecord r2 = parseOk(a.cStr());
        Stage s;
        CHECK(s.place(r2, reg) && s.failures() == 0);
        b = s.write(reg);
        CHECK(t2(s, "e2") && near(t2(s, "e2")->getGlobalPosition().x, 2.0f));
    }
    CHECK(a == b);
    if (a != b) { std::printf("--- a\n%s--- b\n%s", a.cStr(), b.cStr()); }
    reap();
    CHECK(ctx2.stats().transforms == 0);
}

static void testFieldErrors(const StageRegistry& reg) {
    StageRecord r = parseOk(R"({ "stage": 1, "nodes": [
        { "key": "t", "parts": [ { "type": "Transform2D", "position": [1e39, 0], "rotation": 1e39, "scale": [2, 1e39] } ] },
        { "key": "u", "parts": [ { "type": "Transform2D", "position": [1, 2, 3], "rotation": "a", "scale": [3, 4] } ] }
    ] })");
    {
        Stage s;
        CHECK(s.place(r, reg));
        CHECK(s.failures() == 5);   // 유한하지 않은 셋 + 꼴 틀린 둘(그 칸만 버림)
        CHECK(t2(s, "t") && t2(s, "t")->getLocalPosition().x == 0.0f && t2(s, "t")->getLocalRotation().re == 1.0f && t2(s, "t")->getLocalScale().x == 1.0f);
        CHECK(t2(s, "u") && t2(s, "u")->getLocalPosition().x == 0.0f && t2(s, "u")->getLocalScale().y == 4.0f);
    }
    reap();
}

// ---------------------------------------------------------------- 머티리얼 칸·짝 캐시

static void testMaterials(AssetManager& assets, const StageRegistry& reg, StageScene2DContext& ctx, bool withPipeline) {
    const int created0 = g_fake2dCreated;
    String a;
    {
        Stage s;
        CHECK(s.loadSync(assets, "draw.yrstage", reg));
        CHECK(s.failures() == 0);
        const TestDraw* empty = draw(s, "empty");
        const TestDraw* blended = draw(s, "blended");
        const TestDraw* lit = draw(s, "lit");
        const TestDraw* red1 = draw(s, "red1");
        const TestDraw* red2 = draw(s, "red2");
        const TestDraw* red3 = draw(s, "red3");
        const TestDraw* sh1 = draw(s, "shape1");
        const TestDraw* sh2 = draw(s, "shape2");
        const TestDraw* own = draw(s, "own");
        const TestDraw* tx1 = draw(s, "text1");
        const TestDraw* tx2 = draw(s, "text2");
        const TestDraw* tx3 = draw(s, "text3");
        CHECK(empty && blended && lit && red1 && red2 && red3 && sh1 && sh2 && own && tx1 && tx2 && tx3);
        if (!(empty && blended && lit && red1 && red2 && red3 && sh1 && sh2 && own && tx1 && tx2 && tx3)) { return; }
        // 빈 칸 = 종류 기본(빌트인 yr:sprite-blended 과 같은 애셋 → 같은 텍스처면 같은 짝)
        CHECK(!empty->material.asset && empty->material.instance && blended->material.asset == Material2DAsset::defaultFor(Material2DKind::SPRITE));
        CHECK(empty->material.instance.get() == blended->material.instance.get());
        CHECK(lit->material.asset == Material2DAsset::builtin("yr:sprite-lit") && !lit->material.ref);
        // 애셋 경로: 같은 (애셋, 텍스처)는 하나, 텍스처가 다르면 따로
        CHECK(red1->material.asset && red1->material.ref && red1->material.asset->color.y == 0.0f && red1->material.asset == red2->material.asset);
        CHECK(red1->material.asset == red3->material.asset);
        // 도형은 텍스처를 열쇠에 넣지 않음(다른 텍스처를 줘도 같은 짝), owner 는 따로
        CHECK(sh1->material.asset == sh2->material.asset && own->material.asset == sh1->material.asset);
        if (withPipeline) {
            CHECK(empty->material.instance.get() != nullptr);
            CHECK(red1->material.instance.get() == red2->material.instance.get() && red1->material.instance.get() != red3->material.instance.get());
            CHECK(sh1->material.instance.get() == sh2->material.instance.get() && own->material.instance.get() != sh1->material.instance.get());
            CHECK(tx1->material.instance.get() == tx2->material.instance.get() && tx1->material.instance.get() != tx3->material.instance.get());
            CHECK(dynamic_cast<SpriteMaterial*>(lit->material.instance.get()) && dynamic_cast<ShapeMaterial*>(sh1->material.instance.get()));
            CHECK(dynamic_cast<GlyphMaterial*>(tx1->material.instance.get()) && static_cast<GlyphMaterial*>(tx1->material.instance.get())->getSnap());
        }
        else {
            CHECK(!empty->material.instance.get() && !red1->material.instance.get());   // 파이프라인 없음: 짝만
        }
        // 짝: (기본, 없음)·(lit, 없음)·(red, 1)·(red, 2)·(shape, 없음)·(shape, owner 1)·(text, 글꼴 1 쪽 0)·(text, 글꼴 1 쪽 1)
        const StageScene2DContext::Stats st = ctx.stats();
        CHECK(st.materials == 8 && st.materialsCreated == (withPipeline ? 8u : 0u));
        CHECK(g_fake2dCreated == created0 + (withPipeline ? 8 : 0));
        a = s.write(reg);
        CHECK(a.find("\"material\": \"yr:sprite-lit\"") != String::NPOS && a.find("\"material\": \"m/red.yrmat2d\"") != String::NPOS);
        CHECK(a.find("\"material\": \"\"") != String::NPOS);   // 빈 칸은 빈 글자(장의 애셋 칸 규약 — 다시 읽으면 빈 칸)
    }
    reap();
    CHECK(ctx.stats().materials == 0);   // 마지막 몫과 함께 풀림
    {
        // 다시 놓아도 같은 글
        Stage s;
        CHECK(s.loadSync(assets, "draw.yrstage", reg) && s.failures() == 0);
        CHECK(s.write(reg) == a);
    }
    reap();

    // 칸 오류: 종류가 다른 머티리얼·글꼴 없는 글자·모르는 빌트인(애셋 실패 — 부품 빠짐)·못 읽는 애셋
    {
        Stage s;
        CHECK(s.loadSync(assets, "bad.yrstage", reg));
        CHECK(s.stats().partsDropped == 2 && s.failures() == 4);
        CHECK(draw(s, "wrongkind") && !draw(s, "wrongkind")->material.instance);
        CHECK(draw(s, "nofont") && !draw(s, "nofont")->material.instance);
        CHECK(!draw(s, "unknown") && !draw(s, "broken"));
        CHECK(ctx.stats().materials == 0);
    }
    reap();

    // 생성 실패는 캐시에 남기지 않음
    if (withPipeline) {
        g_fake2dFail = true;
        const uint32_t fails0 = ctx.stats().materialFailures;
        {
            Stage s;
            CHECK(s.loadSync(assets, "two.yrstage", reg));
            CHECK(s.failures() == 2 && ctx.stats().materials == 0 && ctx.stats().materialFailures == fails0 + 2);
        }
        g_fake2dFail = false;
        reap();
        {
            Stage s;
            CHECK(s.loadSync(assets, "two.yrstage", reg) && s.failures() == 0 && ctx.stats().materials == 1 && ctx.stats().materialsCreated == 1);
        }
        reap();
    }
}

static void testRefMoves(StageScene2DContext& ctx) {
    StageMaterial2D x, y;
    CHECK(ctx.acquireMaterial(Material2DKind::SHAPE, x, Material2DTarget()));
    CHECK(ctx.acquireMaterial(Material2DKind::SHAPE, y, Material2DTarget()));
    CHECK(ctx.stats().materials == 1 && x.instance && y.instance);
    // 나눠 쥔 짝: 하나를 놓아도 다른 몫이 쥐고 있음(몫 수)
    x.instance.reset();
    CHECK(!x.instance && y.instance && ctx.stats().materials == 1);
    CHECK(ctx.acquireMaterial(Material2DKind::SHAPE, x, Material2DTarget()) && ctx.stats().materials == 1);
    // 다시 받으면 있던 몫을 놓고 새로
    CHECK(ctx.acquireMaterial(Material2DKind::SHAPE, x, Material2DTarget()) && ctx.stats().materials == 1);
    Material2DRef moved(std::move(x.instance));
    CHECK(!x.instance && moved && ctx.stats().materials == 1);
    y.instance.reset();
    CHECK(!y.instance && ctx.stats().materials == 1);   // moved 가 쥠
    Material2DRef other;
    other = std::move(moved);
    CHECK(other && !moved && ctx.stats().materials == 1);
    other = std::move(other);   // 자기 대입은 그대로
    CHECK(other && ctx.stats().materials == 1);
    other.reset();
    CHECK(!other && ctx.stats().materials == 0);
    // 종류가 다르면 false 이고 몫은 빔(있던 몫도 놓음)
    CHECK(ctx.acquireMaterial(Material2DKind::SHAPE, x, Material2DTarget()) && ctx.stats().materials == 1);
    x.asset = Material2DAsset::builtin("yr:sprite-solid");
    CHECK(!ctx.acquireMaterial(Material2DKind::SHAPE, x, Material2DTarget()) && !x.instance && ctx.stats().materials == 0);
    x.asset = nullptr;
    CHECK(!ctx.acquireMaterial(Material2DKind::TEXT, x, Material2DTarget()) && !x.instance);
}

static const char* const DRAW_STAGE = R"({ "stage": 1, "nodes": [
    { "key": "empty", "parts": [ { "type": "TestDraw" } ] },
    { "key": "blended", "parts": [ { "type": "TestDraw", "material": "yr:sprite-blended" } ] },
    { "key": "lit", "parts": [ { "type": "TestDraw", "material": "yr:sprite-lit" } ] },
    { "key": "red1", "parts": [ { "type": "TestDraw", "material": "m/red.yrmat2d", "texture": 1 } ] },
    { "key": "red2", "parts": [ { "type": "TestDraw", "material": "m/red.yrmat2d", "texture": 1 } ] },
    { "key": "red3", "parts": [ { "type": "TestDraw", "material": "m/red.yrmat2d", "texture": 2 } ] },
    { "key": "shape1", "parts": [ { "type": "TestDraw", "kind": "SHAPE", "material": "m/shape.yrmat2d", "texture": 1 } ] },
    { "key": "shape2", "parts": [ { "type": "TestDraw", "kind": "SHAPE", "material": "m/shape.yrmat2d", "texture": 2 } ] },
    { "key": "own", "parts": [ { "type": "TestDraw", "kind": "SHAPE", "material": "m/shape.yrmat2d", "owner": 1 } ] },
    { "key": "text1", "parts": [ { "type": "TestDraw", "kind": "TEXT", "material": "m/text.yrmat2d", "font": 1 } ] },
    { "key": "text2", "parts": [ { "type": "TestDraw", "kind": "TEXT", "material": "m/text.yrmat2d", "font": 1 } ] },
    { "key": "text3", "parts": [ { "type": "TestDraw", "kind": "TEXT", "material": "m/text.yrmat2d", "font": 1, "page": 1 } ] }
] })";

static const char* const BAD_STAGE = R"({ "stage": 1, "nodes": [
    { "key": "wrongkind", "parts": [ { "type": "TestDraw", "material": "yr:shape-blended" } ] },
    { "key": "nofont", "parts": [ { "type": "TestDraw", "kind": "TEXT" } ] },
    { "key": "unknown", "parts": [ { "type": "TestDraw", "material": "yr:sprite-weird" } ] },
    { "key": "broken", "parts": [ { "type": "TestDraw", "material": "m/broken.yrmat2d" } ] }
] })";

static const char* const MIXED_STAGE = R"({ "stage": 1, "nodes": [
    { "key": "world", "parts": [ { "type": "Transform", "position": [0, 1, 2] }, { "type": "RenderItem", "mesh": "yr:box 1 1 1" } ] },
    { "key": "hud", "parts": [ { "type": "Transform2D", "position": [8, 8] }, { "type": "TestDraw", "material": "yr:sprite-solid" } ] }
] })";

static void testMixedStage(AssetManager& assets, const StageRegistry& reg, StageSceneContext& ctx3, StageScene2DContext& ctx2) {
    String a, b;
    {
        Stage s;
        CHECK(s.loadSync(assets, "mixed.yrstage", reg) && s.failures() == 0);
        CHECK(ctx3.stats().transforms == 1 && ctx3.stats().items == 1 && ctx3.stats().shapes == 1);
        CHECK(ctx2.stats().transforms == 1 && ctx2.stats().materials == 1);
        a = s.write(reg);
    }
    reap();
    {
        StageRecord r = parseOk(a.cStr());
        Stage s;
        CHECK(s.place(r, reg) && s.failures() == 0);   // 빌트인뿐이라 관리자 없이도
        b = s.write(reg);
    }
    CHECK(a == b);
    reap();
    CHECK(ctx3.stats().transforms == 0 && ctx2.stats().transforms == 0 && ctx2.stats().materials == 0);
}

// ---------------------------------------------------------------- 그리기 부품·Camera2D(J2D-2)

static const char* const SHEET_A = R"({ "texture": "t/a.tex", "sprites": {
    "a0": { "rect": [0, 0, 8, 8], "origin": [4, 8] },
    "a1": { "rect": [16, 0, 8, 8], "origin": [4, 8] },
    "panel": { "rect": [16, 0, 32, 16], "slice": [4, 3, 2, 1] } } })";
static const char* const ANIM_HERO = R"({ "sheet": "s/a.sheet", "clips": [
    { "name": "idle", "loop": "repeat", "cuts": [ { "sprite": "a0", "ms": 100 } ] },
    { "name": "walk", "loop": "repeat", "cuts": [ { "sprite": "a0", "ms": 100 }, { "sprite": "a1", "ms": 100 } ] } ] })";
static const char* const TILESET_A = R"({ "texture": "t/a.tex", "tile": [8, 8] })";
static const char* const TILEMAP_LEVEL = R"({ "cell": [8, 8], "layers": [
    { "name": "g", "tileset": "m/a.tileset", "size": [4, 2], "chunk": 2 },
    { "name": "d", "tileset": "m/a.tileset", "size": [2, 2], "priority": 3 } ] })";
static const char* const TILEMAP_HIGH = R"({ "cell": [8, 8], "layers": [ { "name": "g", "tileset": "m/a.tileset", "size": [1, 1], "priority": 32000 } ] })";

static const char* const PARTS_STAGE = R"({ "stage": 1, "nodes": [
    { "key": "sp1", "parts": [ { "type": "Transform2D", "position": [100, 50] },
        { "type": "Sprite", "sheet": "s/a.sheet", "sprite": "a1", "color": [1, 0, 0, 1], "sortPriority": 3, "sortBias": 0.5, "motion": "STATIC" } ] },
    { "key": "sp2", "parts": [ { "type": "Sprite", "texture": "t/a.tex", "uv": [0, 0, 0.5, 1], "pivot": [0.5, 1], "flipX": true, "color": [0.5, 0.5, 0.5, 0.5] } ] },
    { "key": "sp3", "parts": [ { "type": "Sprite" } ] },
    { "key": "sp4", "parts": [ { "type": "Sprite", "sheet": "s/a.sheet", "size": [10, 20], "flipY": true, "texture": "t/a.tex" } ] },
    { "key": "sp5", "parts": [ { "type": "Sprite", "texture": "t/a.tex", "size": [3, 4] } ] },
    { "key": "an", "parts": [ { "type": "Transform2D", "position": [5, 6] },
        { "type": "SpriteAnim", "animation": "s/hero.anim", "clip": "walk", "autoplay": false, "speed": 2, "color": [0, 1, 0, 1], "sortPriority": -4 } ] },
    { "key": "an2", "parts": [ { "type": "SpriteAnim", "animation": "s/hero.anim", "material": "m/lit.yrmat2d" } ] },
    { "key": "ns1", "parts": [ { "type": "NineSlice", "sheet": "s/a.sheet", "sprite": "panel", "size": [40, 30], "borderScale": 2 } ] },
    { "key": "ns2", "parts": [ { "type": "NineSlice", "texture": "t/a.tex", "uv": [0, 0, 1, 1], "innerUv": [0.25, 0.25, 0.75, 0.75],
        "border": [1, 2, 3, 4], "size": [50, 60], "pivot": [0.5, 0.5], "motion": "SEMI" } ] },
    { "key": "ns3", "parts": [ { "type": "NineSlice", "sheet": "s/a.sheet", "sprite": "panel" } ] },
    { "key": "sh1", "parts": [ { "type": "Shape", "shape": "ELLIPSE", "size": [20, 10], "pivot": [0, 0], "cornerRadius": 2, "strokeWidth": 1,
        "strokeColor": [0, 1, 0, 1], "gradient": "LINEAR", "gradientSpread": "REFLECT", "gradientFrom": [0, 0], "gradientTo": [20, 0],
        "gradientOffsets": [0, 0.5, 1], "gradientColors": [[1, 0, 0, 1], [0, 1, 0, 1], [0, 0, 1, 0.5]] } ] },
    { "key": "sh2", "parts": [ { "type": "Shape" } ] },
    { "key": "sh3", "parts": [ { "type": "Shape", "size": [4, 4] } ] },
    { "key": "pl", "parts": [ { "type": "Polyline", "points": [[0, 0], [10, 0], [10, 10.5]], "width": 2, "pixelWidth": true, "join": "ROUND",
        "cap": "SQUARE", "miterLimit": 3, "closed": true, "gradient": "RADIAL", "gradientFrom": [5, 5], "gradientTo": [10, 8],
        "gradientOffsets": [0, 1], "gradientColors": [[1, 1, 1, 1], [0, 0, 0, 1]] } ] },
    { "key": "pg", "parts": [ { "type": "Polygon", "points": [[0, 0], [8, 0], [8, 8], [0, 8]], "color": [0, 0, 1, 1], "gradient": "ANGULAR",
        "gradientFrom": [4, 4], "gradientTo": [8, 4], "gradientOffsets": [0.25], "gradientColors": [[1, 0, 0, 1]] } ] },
    { "key": "tx", "parts": [ { "type": "Text", "font": "f/a.yrfont", "text": "AB A", "size": 16, "box": [100, 0], "align": "CENTER",
        "valign": "MIDDLE", "lineSpacing": 1.5, "letterSpacing": 1, "wrap": false, "overflow": "CLIP", "color": [1, 1, 0, 1], "material": "m/text.yrmat2d" } ] },
    { "key": "tm", "parts": [ { "type": "Transform2D", "position": [-8, -8] },
        { "type": "TileMap", "map": "m/level.tilemap", "sortPriority": 10, "sortBias": 0.25, "color": [1, 1, 1, 0.5], "motion": "STATIC" } ] },
    { "key": "cam", "parts": [ { "type": "Camera2D", "viewSize": [320, 180], "zoom": 2, "follow": "@sp1", "deadZone": [4, 5], "halfLife": 0.25,
        "bounds": [-1000, -1000, 1000, 1000], "pixelSnap": true } ] },
    { "key": "cam2", "parts": [ { "type": "Transform2D", "position": [7, 8] }, { "type": "Camera2D" } ] },
    { "key": "cam3", "parts": [ { "type": "Camera2D", "follow": "@sh2" } ] }
] })";

static const char* const PARTS_BAD = R"({ "stage": 1, "nodes": [
    { "key": "e1", "parts": [ { "type": "Sprite", "color": [2, 0, 0, 1] } ] },
    { "key": "e2", "parts": [ { "type": "Sprite", "sortPriority": 40000 } ] },
    { "key": "e3", "parts": [ { "type": "Shape", "motion": "FAST" } ] },
    { "key": "e4", "parts": [ { "type": "Shape", "gradient": "LINEAR", "gradientOffsets": [0], "gradientColors": [[1, 0, 0, 1], [0, 0, 0, 1]] } ] },
    { "key": "e5", "parts": [ { "type": "Polygon", "points": [[0, 0], [1, 0], [0, 1]], "gradient": "RADIAL", "gradientOffsets": [0],
        "gradientColors": [[2, 0, 0, 1]] } ] },
    { "key": "e6", "parts": [ { "type": "Polyline", "points": [[0, 0]] } ] },
    { "key": "e7", "parts": [ { "type": "Polygon", "points": [[0, 0], [1, 1]] } ] },
    { "key": "e8", "parts": [ { "type": "Sprite", "sheet": "s/a.sheet", "sprite": "nope" } ] },
    { "key": "e9", "parts": [ { "type": "Text", "text": "A" } ] },
    { "key": "e10", "parts": [ { "type": "TileMap" } ] },
    { "key": "e11", "parts": [ { "type": "SpriteAnim" } ] },
    { "key": "e12", "parts": [ { "type": "SpriteAnim", "animation": "s/hero.anim", "material": "yr:shape-blended" } ] },
    { "key": "e13", "parts": [ { "type": "TileMap", "map": "m/high.tilemap", "sortPriority": 1000 } ] },
    { "key": "e14", "parts": [ { "type": "Camera2D", "zoom": 0 } ] },
    { "key": "e15", "parts": [ { "type": "Camera2D", "bounds": [10, 0, 0, 10] } ] },
    { "key": "e16", "parts": [ { "type": "Shape", "size": [-1, 1] } ] },
    { "key": "e17", "parts": [ { "type": "SpriteAnim", "animation": "s/hero.anim", "speed": -1 } ] },
    { "key": "e18", "parts": [ { "type": "SpriteAnim", "animation": "s/hero.anim", "clip": "nope" } ] },
    { "key": "e19", "parts": [ { "type": "Shape", "strokeColor": [0, 0, 0, 2] } ] },
    { "key": "e20", "parts": [ { "type": "Text", "font": "f/bad.yrfont" } ] },
    { "key": "e21", "parts": [ { "type": "Sprite", "material": "yr:shape-blended" } ] },
    { "key": "e22", "parts": [ { "type": "Camera2D", "viewSize": [0, 10] } ] },
    { "key": "e23", "parts": [ { "type": "Shape", "gradient": "LINEAR", "gradientOffsets": [1, 0], "gradientColors": [[1, 0, 0, 1], [0, 0, 0, 1]] } ] },
    { "key": "e24", "parts": [ { "type": "TileMap", "map": "m/level.tilemap", "material": "yr:sprite-blended" } ] }
] })";

static const char* const PARTS_EDITING = R"({ "stage": 1, "nodes": [
    { "key": "a", "parts": [ { "type": "Text" }, { "type": "Transform2D" } ] },
    { "key": "b", "parts": [ { "type": "TileMap" } ] },
    { "key": "c", "parts": [ { "type": "SpriteAnim" } ] },
    { "key": "d", "parts": [ { "type": "Polyline", "points": [] } ] },
    { "key": "e", "parts": [ { "type": "Polygon", "points": [[0, 0]] } ] },
    { "key": "f", "parts": [ { "type": "Sprite" }, { "type": "Camera2D" } ] }
] })";

template<class P> static P* part2(const Stage& s, const char* key) {
    return s.find(StageKey(key)).getComponent<P, NEVER, 0, Reap::MarkCompact>().operator->();
}
template<class P> static P* partLive(const Stage& s, const char* key) {
    return s.find(StageKey(key)).getComponent<P>().operator->();
}

static bool sameVec4(const vec4& a, const vec4& b) { return a.x == b.x && a.y == b.y && a.z == b.z && a.w == b.w; }

static void checkDrawParts(const Stage& s, StageScene2DContext& ctx, bool withPipeline) {
    // ---- Sprite
    const StageSprite2D* sp1 = part2<StageSprite2D>(s, "sp1");
    const StageSprite2D* sp2 = part2<StageSprite2D>(s, "sp2");
    const StageSprite2D* sp3 = part2<StageSprite2D>(s, "sp3");
    const StageSprite2D* sp4 = part2<StageSprite2D>(s, "sp4");
    const StageSprite2D* sp5 = part2<StageSprite2D>(s, "sp5");
    CHECK(sp1 && sp2 && sp3 && sp4 && sp5);
    if (!(sp1 && sp2 && sp3 && sp4 && sp5)) { return; }
    const SpriteSheet& sheet = *sp1->sheet;
    {
        const FakeDraw2DRecord* r = fakeDraw2D(&sp1->slot->batch);
        const Sprite want = sheet.sprite(sheet.find("a1"));
        CHECK(r && r->count == 1 && sameVec4(r->sprite.uv, want.uv) && r->sprite.size.x == want.size.x && r->sprite.size.y == want.size.y);
        CHECK(r && r->sprite.pivot.x == want.pivot.x && r->sprite.pivot.y == want.pivot.y && r->sprite.color == 0xFF0000FFu);
        const RenderItem2D<>& item = sp1->slot->item;
        CHECK(item.getSortPriority() == 3 && item.getSortBias() == 0.5f && item.getMotion() == SceneMotion::STATIC);
        CHECK(item.source.hasParent() && near(item.source.getGlobalTransform().at(0, 2), 100.0f) && near(item.source.getGlobalTransform().at(1, 2), 50.0f));
    }
    {
        const FakeDraw2DRecord* r = fakeDraw2D(&sp2->slot->batch);
        // texture: uv 영역의 텍스처 픽셀(32×16 의 반 × 전체 = 16×16), flipX 로 너비 음수, pivot 그대로, 반올림(0.5 → 128)
        CHECK(r && r->sprite.size.x == -16.0f && r->sprite.size.y == 16.0f && r->sprite.pivot.x == 0.5f && r->sprite.pivot.y == 1.0f);
        CHECK(r && sameVec4(r->sprite.uv, vec4(0, 0, 0.5f, 1)) && r->sprite.color == 0x80808080u);
        CHECK(sp2->slot->item.getMotion() == SceneMotion::DYNAMIC && sp2->slot->item.getSortPriority() == 0 && !sp2->slot->item.source.hasParent());
    }
    {
        const FakeDraw2DRecord* r3 = fakeDraw2D(&sp3->slot->batch);
        CHECK(r3 && r3->sprite.size.x == 1.0f && r3->sprite.size.y == 1.0f && r3->sprite.color == 0xFFFFFFFFu);
        // 시트가 있으면 sprite 가 비면 0 번, size 를 주면 크기만(원점 비율·uv 는 시트), 텍스처 칸은 보지 않음
        const FakeDraw2DRecord* r4 = fakeDraw2D(&sp4->slot->batch);
        const Sprite want = sheet.sprite(0);
        CHECK(r4 && r4->sprite.size.x == 10.0f && r4->sprite.size.y == -20.0f && sameVec4(r4->sprite.uv, want.uv) && r4->sprite.pivot.x == want.pivot.x);
        const FakeDraw2DRecord* r5 = fakeDraw2D(&sp5->slot->batch);
        CHECK(r5 && r5->sprite.size.x == 3.0f && r5->sprite.size.y == 4.0f && r5->sprite.pivot.x == 0.0f);
    }
    // 같은 (기본 머티리얼, 텍스처) 짝: sp1·sp4(시트의 텍스처)·sp2·sp5(같은 텍스처 애셋) 넷이 하나, sp3(텍스처 없음)은 따로
    CHECK(sp1->material.instance && sp1->material.instance.get() == sp2->material.instance.get());
    if (withPipeline) {
        CHECK(sp1->material.instance.get() && sp1->material.instance.get() == sp4->material.instance.get() &&
              sp1->material.instance.get() == sp5->material.instance.get() && sp1->material.instance.get() != sp3->material.instance.get());
        CHECK(sp1->slot->item.getMaterial() == sp1->material.instance.get());
    }

    // ---- SpriteAnim
    StageSpriteAnim2D* an = partLive<StageSpriteAnim2D>(s, "an");
    StageSpriteAnim2D* an2 = partLive<StageSpriteAnim2D>(s, "an2");
    CHECK(an && an2);
    if (an && an2) {
        CHECK(an->animation && an->clip == "walk" && !an->autoplay && an->speed == 2.0f && an->draw.sortPriority == -4);
        CHECK(an->live == withPipeline && an2->live == withPipeline);
        if (withPipeline) {
            SpriteAnimRenderer& r = *an->renderer;
            CHECK(r.animation() == an->animation.get() && r.animator.clip() == 1 && r.animator.isPaused() && r.animator.speed() == 2.0f);
            CHECK(r.getColor() == 0xFF00FF00u && r.materialCountOf() == 1 && r.material(0)->getColor().x == 1.0f);
            CHECK(r.item.getSortPriority() == -4 && r.item.source.hasParent() && near(r.item.source.getGlobalTransform().at(0, 2), 5.0f));
            CHECK(r.item.getMaterial() == r.material(0));
            SpriteAnimRenderer& r2 = *an2->renderer;
            CHECK(r2.animator.clip() == 0 && !r2.animator.isPaused() && r2.material(0)->getColor().y == 0.5f);   // 머티리얼 애셋의 색
            CHECK(an->renderer != an2->renderer && r.material(0) != r2.material(0));   // 노드끼리 나누지 않음
        }
        else {
            CHECK(!an->renderer->animation() && !an2->renderer->animation());
        }
    }

    // ---- NineSlice
    const StageNineSlice2D* ns1 = part2<StageNineSlice2D>(s, "ns1");
    const StageNineSlice2D* ns2 = part2<StageNineSlice2D>(s, "ns2");
    const StageNineSlice2D* ns3 = part2<StageNineSlice2D>(s, "ns3");
    CHECK(ns1 && ns2 && ns3);
    if (ns1 && ns2 && ns3) {
        const uint32_t panel = sheet.find("panel");
        const FakeDraw2DRecord* r1 = fakeDraw2D(ns1->renderer);
        const NineSlice want1 = sheet.nineSlice(panel, vec2(40, 30), 2.0f);
        CHECK(r1 && r1->count == 1 && sameVec4(r1->slice.uv, want1.uv) && sameVec4(r1->slice.innerUv, want1.innerUv) && sameVec4(r1->slice.border, want1.border));
        CHECK(r1 && r1->slice.size.x == 40.0f && r1->slice.size.y == 30.0f && r1->slice.border.x == 8.0f && r1->slice.color == 0xFFFFFFFFu);
        const FakeDraw2DRecord* r2 = fakeDraw2D(ns2->renderer);
        CHECK(r2 && sameVec4(r2->slice.innerUv, vec4(0.25f, 0.25f, 0.75f, 0.75f)) && sameVec4(r2->slice.border, vec4(1, 2, 3, 4)));
        CHECK(r2 && r2->slice.size.x == 50.0f && r2->slice.size.y == 60.0f && r2->slice.pivot.x == 0.5f && ns2->renderer->item.getMotion() == SceneMotion::SEMI);
        const FakeDraw2DRecord* r3 = fakeDraw2D(ns3->renderer);   // size 0: 시트 스프라이트 픽셀 크기
        CHECK(r3 && r3->slice.size.x == 16.0f && r3->slice.size.y == 16.0f && r3->slice.border.y == 3.0f);
        if (withPipeline) { CHECK(ns1->material.instance.get() && ns1->material.instance.get() == ns3->material.instance.get() && ns1->material.instance.get() == ns2->material.instance.get()); }
    }

    // ---- Shape
    const StageShape2D* sh1 = part2<StageShape2D>(s, "sh1");
    const StageShape2D* sh2 = part2<StageShape2D>(s, "sh2");
    const StageShape2D* sh3 = part2<StageShape2D>(s, "sh3");
    CHECK(sh1 && sh2 && sh3);
    if (sh1 && sh2 && sh3) {
        const FakeDraw2DRecord* r1 = fakeDraw2D(sh1->renderer);
        CHECK(r1 && r1->shape.kind == SdfShapeKind::ELLIPSE && r1->shape.halfSize.x == 10.0f && r1->shape.halfSize.y == 5.0f);
        CHECK(r1 && r1->shape.center.x == 10.0f && r1->shape.center.y == 5.0f && r1->shape.cornerRadius == 2.0f && r1->shape.strokeWidth == 1.0f);
        CHECK(r1 && r1->shape.strokeColor == 0xFF00FF00u && r1->shape.fillColor == 0xFFFFFFFFu);
        const FakeDraw2DRecord* r2 = fakeDraw2D(sh2->renderer);   // 기본: 가운데 원점 1×1, 검은 테두리 색
        CHECK(r2 && r2->shape.kind == SdfShapeKind::ROUND_RECT && r2->shape.halfSize.x == 0.5f && r2->shape.center.x == 0.0f && r2->shape.center.y == 0.0f);
        CHECK(r2 && r2->shape.strokeColor == 0xFF000000u && r2->shape.strokeWidth == 0.0f);
        // 띠가 있는 도형은 그 노드만의 머티리얼, 없는 도형끼리는 나눔
        CHECK(sh1->material.instance && sh2->material.instance && (sh1->material.instance.get() != nullptr) == withPipeline);
        if (withPipeline) {
            CHECK(sh1->material.instance.get() != sh2->material.instance.get() && sh2->material.instance.get() == sh3->material.instance.get());
            const FakeDraw2DRecord* g = fakeDraw2D(sh1->material.instance.get());
            CHECK(g && g->gradientOn && g->gradient.kind == GradientKind::LINEAR && g->gradient.spread == GradientSpread::REFLECT && g->gradient.stopCount == 3);
            CHECK(g && g->gradient.b.x == 20.0f && g->gradient.stops[1] == 0.5f && g->gradient.colors[0] == 0xFF0000FFu && g->gradient.colors[2] == 0x80FF0000u);
            CHECK(!fakeDraw2D(sh2->material.instance.get()));   // 띠 없는 머티리얼에는 setGradient 를 부르지 않음
        }
    }

    // ---- Polyline·Polygon
    const StagePolyline2D* pl = part2<StagePolyline2D>(s, "pl");
    const StagePolygon2D* pg = part2<StagePolygon2D>(s, "pg");
    CHECK(pl && pg);
    if (pl && pg) {
        const FakeDraw2DRecord* r = fakeDraw2D(pl->renderer);
        CHECK(r && r->points.size() == 3 && r->points[2].y == 10.5f && r->line.count == 3 && r->line.width == 2.0f && r->line.pixelWidth);
        CHECK(r && r->line.join == LineJoin::ROUND && r->line.cap == LineCap::SQUARE && r->line.miterLimit == 3.0f && r->line.closed);
        const FakeDraw2DRecord* q = fakeDraw2D(pg->renderer);
        CHECK(q && q->points.size() == 4 && q->points[2].x == 8.0f && q->color == 0xFFFF0000u);
        if (withPipeline) {
            const FakeDraw2DRecord* g1 = fakeDraw2D(pl->material.instance.get());
            CHECK(g1 && g1->gradient.kind == GradientKind::RADIAL && g1->gradient.a.x == 5.0f && g1->gradient.stopCount == 2 && g1->gradient.spread == GradientSpread::PAD);
            const FakeDraw2DRecord* g2 = fakeDraw2D(pg->material.instance.get());
            CHECK(g2 && g2->gradient.kind == GradientKind::ANGULAR && g2->gradient.stopCount == 1 && g2->gradient.stops[0] == 0.25f);
        }
    }

    // ---- Text: 페이지마다 항목·몫(처음 나온 차례), 그 페이지의 글자만
    StageText2D* tx = part2<StageText2D>(s, "tx");
    CHECK(tx);
    if (tx) {
        CHECK(tx->slot->runs.size() == 2 && tx->pages.size() == 2);
        if (tx->slot->runs.size() == 2) {
            const FakeDraw2DRecord* r0 = fakeDraw2D(&tx->slot->runs[0]->run);
            const FakeDraw2DRecord* r1 = fakeDraw2D(&tx->slot->runs[1]->run);
            CHECK(r0 && r0->page == 0 && r0->count == 2 && r0->color == 0xFF00FFFFu);
            CHECK(r1 && r1->page == 1 && r1->count == 1);
            if (withPipeline) {
                CHECK(tx->pages[0].get() && tx->pages[0].get() != tx->pages[1].get() && tx->slot->runs[1]->item.getMaterial() == tx->pages[1].get());
                CHECK(static_cast<GlyphMaterial*>(tx->pages[0].get())->getSnap());   // m/text.yrmat2d snap
            }
        }
        CHECK(tx->align == TextHorizontalAlign::CENTER && tx->valign == TextVerticalAlign::MIDDLE && tx->overflow == TextOverflow::CLIP && !tx->wrap);
    }

    // ---- TileMap: 층 우선순위 + sortPriority, 색 = 애셋 색 × color
    StageTileMap2D* tm = partLive<StageTileMap2D>(s, "tm");
    CHECK(tm);
    if (tm) {
        CHECK(tm->live == withPipeline);
        if (withPipeline) {
            TileMapRenderer& r = *tm->renderer;
            CHECK(r.itemCount() == 3 && r.material(0)->getColor().w == 0.5f && r.material(1)->getColor().x == 1.0f);
            RenderItem2D<>* items = r.items();
            CHECK(items[0].getSortPriority() == 10 && items[1].getSortPriority() == 10 && items[2].getSortPriority() == 13);
            CHECK(items[2].getSortBias() == 0.25f && items[2].getMotion() == SceneMotion::STATIC && near(items[2].source.getGlobalTransform().at(0, 2), -8.0f));
            CHECK(r.map.layer(1).getSortPriority() == 13 && tm->map->layer(1).getSortPriority() == 3);   // 애셋은 그대로
        }
    }

    // ---- Camera2D
    StageCamera2D* cam = partLive<StageCamera2D>(s, "cam");
    StageCamera2D* cam2 = partLive<StageCamera2D>(s, "cam2");
    StageCamera2D* cam3 = partLive<StageCamera2D>(s, "cam3");
    CHECK(cam && cam2 && cam3);
    if (cam && cam2 && cam3) {
        CHECK(cam->follow == s.find(StageKey("sp1")) && cam->rig->getZoom() == 2.0f && cam->rig->getPixelSnap() && cam->rig->getHalfLife() == 0.25f);
        CHECK(cam->rig->getViewSize().x == 320.0f && cam->rig->getBounds().max.x == 1000.0f);
        CHECK(near(cam->rig->getCenter().x, 100.0f) && near(cam->rig->getCenter().y, 50.0f));   // 놓은 뒤 바로 대상으로
        CHECK(near(cam2->rig->getCenter().x, 7.0f) && near(cam2->rig->getCenter().y, 8.0f));   // follow 없음: 자기 노드
        CHECK(near(cam3->rig->getCenter().x, 0.0f) && near(cam3->rig->getCenter().y, 0.0f));   // 대상에 Transform2D 없음: 원점
    }
    (void)ctx;
}

static void testDrawParts(AssetManager& assets, const StageRegistry& reg, StageScene2DContext& ctx, bool withPipeline) {
    const int created0 = g_fake2dCreated;
    String a;
    {
        fakeDraw2DReset();
        Stage s;
        CHECK(s.loadSync(assets, "parts.yrstage", reg));
        CHECK(s.failures() == 0 && s.stats().partsDropped == 0);
        if (s.failures()) { std::printf("  parts failures %u\n", s.failures()); }
        checkDrawParts(s, ctx, withPipeline);
        if (withPipeline) {
            // 짝: 스프라이트(텍스처)·(없음), 9-slice(텍스처), 도형 띠 하나·나눔 하나, 선·다각형(띠 owner 둘), 글자 페이지 둘
            // + 렌더러 안 머티리얼: 애니 둘(시트 하나씩)·타일맵 층 둘
            const StageScene2DContext::Stats st = ctx.stats();
            CHECK(st.materials == 9 && st.materialsCreated == 9);
            CHECK(g_fake2dCreated == created0 + 9 + 2 + 2);
        }
        // 카메라는 매 프레임 따라감: 대상을 옮기면 반감기로 다가감, follow 를 바꾸면 다음 프레임에 다시 이음
        StageCamera2D* cam = partLive<StageCamera2D>(s, "cam");
        Transform2D<>* target = t2(s, "sp1");
        if (cam && target) {
            target->setLocalPosition(vec2(200, 50));
            for (int i = 0; i < 3; ++i) { Updator::update(Duration::ms(100)); }
            const float x = cam->rig->getCenter().x;
            CHECK(x > 120.0f && x < 196.0f);
            cam->follow = s.find(StageKey("cam2"));
            Updator::update(Duration::ms(1000));
            CHECK(cam->followed == cam->follow && cam->rig->getCenter().x < x);
            cam->follow = s.find(StageKey("sp1"));
            target->setLocalPosition(vec2(100, 50));   // 쓴 글을 다시 놓는 아래 확인이 같은 값을 보게
            Updator::update(Duration::ms(1));
        }
        a = s.write(reg);
        CHECK(a.find("\"gradientColors\": [\n") != String::NPOS && a.find("\"follow\": \"@sp1\"") != String::NPOS);
        CHECK(a.find("\"motion\": \"STATIC\"") != String::NPOS && a.find("\"shape\": \"ELLIPSE\"") != String::NPOS);
    }
    reap();
    CHECK(ctx.stats().materials == 0);
    {
        // 다시 읽어 놓아도 같은 값·같은 글
        StageRecord r = parseOk(a.cStr());
        fakeDraw2DReset();
        Stage s;
        CHECK(s.insert(Stage::NONE, 0, r, reg, &assets) != Stage::NONE);
        CHECK(s.failures() == 0);
        checkDrawParts(s, ctx, withPipeline);
        CHECK(s.write(reg) == a);
        if (s.write(reg) != a) { std::printf("--- a\n%s--- b\n%s", a.cStr(), s.write(reg).cStr()); }
    }
    reap();

    // 칸 오류
    {
        Stage s;
        CHECK(s.loadSync(assets, "partsbad.yrstage", reg));
        const uint32_t want = withPipeline ? 24u : 23u;   // 노드마다 하나, e18(없는 클립)은 렌더러를 만들 때만
        CHECK(s.failures() == want && s.stats().partsDropped == 1);
        if (s.failures() != want) { std::printf("  bad failures %u (want %u)\n", s.failures(), want); }
        CHECK(part2<StageShape2D>(s, "e3") && part2<StageShape2D>(s, "e3")->draw.motion == SceneMotion::DYNAMIC);   // 모르는 이름은 그 칸만
        CHECK(!part2<StageText2D>(s, "e20"));   // 못 읽는 애셋: 부품 빠짐
        // 유한하지 않은 sortBias(장 글로는 못 씀): setField 로 넣으면 거절
        uint32_t slot = Stage::NONE;
        for (uint32_t i = 0; i < s.nodeSlots(); ++i) {
            if (s.nodeView(i).path == "e3" && !detail::EntityInternal::isEmpty(s.nodeView(i).entity)) { slot = i; }
        }
        StageValue inf;
        inf.kind = StageValue::Kind::NUMBERS;
        inf.count = 1;
        inf.numbers[0] = double(INFINITY);
        CHECK(slot != Stage::NONE && !s.setField(slot, "Shape", "sortBias", inf, reg, &assets) && s.failures() == 1);
    }
    reap();
    CHECK(ctx.stats().materials == 0);
}

// ---------------------------------------------------------------- 패스·효과(J2D-4)

static const char* const FX_STAGE = R"({ "stage": 1, "nodes": [
    { "key": "m", "parts": [ { "type": "Transform2D", "position": [10, 20] },
        { "type": "Mask2D", "texture": "t/a.tex", "size": [32, 16], "channel": "RED", "invert": true } ] },
    { "key": "m0", "parts": [ { "type": "Mask2D", "texture": "t/a.tex", "pivot": [0.5, 0.5] } ] },
    { "key": "ms", "parts": [ { "type": "Sprite", "texture": "t/a.tex", "mask": "@m", "scissor": [1, 2, 30, 40] } ] },
    { "key": "ms2", "parts": [ { "type": "Sprite", "texture": "t/a.tex", "mask": "@m" } ] },
    { "key": "plain", "parts": [ { "type": "Sprite", "texture": "t/a.tex" } ] },
    { "key": "plain2", "parts": [ { "type": "Sprite", "texture": "t/a.tex" } ] },
    { "key": "msh", "parts": [ { "type": "Shape", "size": [4, 4], "mask": "@m0" } ] },
    { "key": "mt", "parts": [ { "type": "Text", "font": "f/a.yrfont", "text": "AB", "mask": "@m" } ] },
    { "key": "mtm", "parts": [ { "type": "TileMap", "map": "m/level.tilemap", "mask": "@m", "scissor": [0, 0, 8, 8] } ] },
    { "key": "lit", "parts": [ { "type": "Sprite", "texture": "t/a.tex", "material": "m/litn.yrmat2d" } ] },
    { "key": "l1", "parts": [ { "type": "Transform2D", "position": [5, 6] },
        { "type": "Light2D", "kind": "SPOT", "color": [1, 0.5, 0.25], "intensity": 2, "range": 100, "height": 30, "innerAngle": 0.25,
          "outerAngle": 0.5, "elevation": 0.75, "castShadow": false, "sourceRadius": 3 } ] },
    { "key": "l2", "parts": [ { "type": "Light2D" } ] },
    { "key": "env", "parts": [ { "type": "Lighting2D", "ambient": [0.125, 0.25, 0.5], "shadow": "HORIZON", "heightMargin": 0.25 } ] }
] })";

static const char* const FX_BAD = R"({ "stage": 1, "nodes": [
    { "key": "m", "parts": [ { "type": "Mask2D", "texture": "t/a.tex" } ] },
    { "key": "nomask", "parts": [ { "type": "Transform2D" } ] },
    { "key": "b1", "parts": [ { "type": "Sprite", "texture": "t/a.tex", "mask": "@nomask" } ] },
    { "key": "b2", "parts": [ { "type": "Sprite", "texture": "t/a.tex", "material": "yr:sprite-lit", "mask": "@m" } ] },
    { "key": "b3", "parts": [ { "type": "Sprite", "scissor": [0.5, 0, 1, 1] } ] },
    { "key": "b4", "parts": [ { "type": "Sprite", "scissor": [0, 0, -1, 1] } ] },
    { "key": "b5", "parts": [ { "type": "Light2D", "range": -1 } ] },
    { "key": "b6", "parts": [ { "type": "Light2D", "kind": "SPOT", "innerAngle": 1, "outerAngle": 0.5 } ] },
    { "key": "b7", "parts": [ { "type": "Lighting2D", "ambient": [-1, 0, 0] } ] },
    { "key": "b8", "parts": [ { "type": "Lighting2D", "heightMargin": -1 } ] },
    { "key": "b9", "parts": [ { "type": "Mask2D", "texture": "t/a.tex", "size": [-1, 1] } ] },
    { "key": "b10", "parts": [ { "type": "Sprite", "texture": "t/a.tex", "material": "m/custom.yrmat2d" } ] },
    { "key": "b11", "parts": [ { "type": "Shape", "material": "yr:shape-lit", "mask": "@m" } ] },
    { "key": "b12", "parts": [ { "type": "TileMap", "map": "m/level.tilemap", "material": "m/littile.yrmat2d", "mask": "@m" } ] }
] })";

static const char* const FX_CUSTOM = R"({ "stage": 1, "nodes": [
    { "key": "m", "parts": [ { "type": "Mask2D", "texture": "t/a.tex" } ] },
    { "key": "c1", "parts": [ { "type": "Sprite", "texture": "t/a.tex", "material": "m/custom.yrmat2d" } ] },
    { "key": "c2", "parts": [ { "type": "Sprite", "texture": "t/a.tex", "material": "m/custom.yrmat2d" } ] },
    { "key": "c3", "parts": [ { "type": "Shape", "material": "m/customshape.yrmat2d" } ] },
    { "key": "c4", "parts": [ { "type": "Sprite", "texture": "t/a.tex" } ] },
    { "key": "e1", "parts": [ { "type": "SpriteAnim", "animation": "s/hero.anim", "material": "m/custom.yrmat2d" } ] },
    { "key": "e2", "parts": [ { "type": "Shape", "material": "m/customshape.yrmat2d", "gradient": "LINEAR", "gradientOffsets": [0, 1],
        "gradientColors": [[1, 0, 0, 1], [0, 0, 1, 1]] } ] },
    { "key": "e3", "parts": [ { "type": "Sprite", "texture": "t/a.tex", "material": "m/custom.yrmat2d", "mask": "@m" } ] },
    { "key": "e4", "parts": [ { "type": "TileMap", "map": "m/level.tilemap", "material": "m/customtile.yrmat2d" } ] }
] })";

static void testPassParts(AssetManager& assets, const StageRegistry& reg, StageScene2DContext& ctx, bool withPipeline) {
    String a;
    {
        fakeDraw2DReset();
        Stage s;
        CHECK(s.loadSync(assets, "fx.yrstage", reg));
        CHECK(s.failures() == 0 && s.stats().partsDropped == 0);
        if (s.failures()) { std::printf("  fx failures %u\n", s.failures()); }
        const StageSprite2D* ms = part2<StageSprite2D>(s, "ms");
        const StageSprite2D* ms2 = part2<StageSprite2D>(s, "ms2");
        const StageSprite2D* plain = part2<StageSprite2D>(s, "plain");
        const StageSprite2D* plain2 = part2<StageSprite2D>(s, "plain2");
        const StageSprite2D* lit = part2<StageSprite2D>(s, "lit");
        const StageTileMap2D* mtm = partLive<StageTileMap2D>(s, "mtm");
        const StageShape2D* msh = part2<StageShape2D>(s, "msh");
        const StageMask2D* m = part2<StageMask2D>(s, "m");
        CHECK(ms && ms2 && plain && plain2 && lit && mtm && msh && m && part2<StageText2D>(s, "mt"));
        if (!(ms && ms2 && plain && plain2 && lit && mtm && msh && m)) { return; }
        // 가위: 항목(스프라이트)·타일맵 렌더러, 칸이 0 이면 없음
        CHECK(ms->slot->item.hasScissorRect() && !plain->slot->item.hasScissorRect());
        const ScissorRect2D r = ms->slot->item.getScissorRect();
        CHECK(r.x == 1 && r.y == 2 && r.width == 30 && r.height == 40);
        CHECK(ms->draw.mask == s.find(StageKey("m")) && plain->draw.mask == Entity(nullptr));
        CHECK(m->self && m->channel == MaskChannel::RED && m->invert);
        Mask2D built;
        CHECK(m->build(&built) && built.isValid());
        if (built.texture) {
            // 사각 (10, 20)–(42, 36) → uv (0, 0)–(1, 1)
            const vec2 u0 = built.maskUv(vec2(10, 20)), u1 = built.maskUv(vec2(42, 36));
            CHECK(near(u0.x, 0.0f) && near(u0.y, 0.0f) && near(u1.x, 1.0f) && near(u1.y, 1.0f));
        }
        // 크기 0 = 텍스처 픽셀 크기(32×16), pivot 가운데, Transform2D 없음 = 월드
        Mask2D built0;
        CHECK(part2<StageMask2D>(s, "m0") && part2<StageMask2D>(s, "m0")->build(&built0));
        if (built0.texture) {
            const vec2 u0 = built0.maskUv(vec2(-16, -8)), u1 = built0.maskUv(vec2(16, 8));
            CHECK(near(u0.x, 0.0f) && near(u0.y, 0.0f) && near(u1.x, 1.0f) && near(u1.y, 1.0f));
        }
        if (withPipeline) {
            const FakeDraw2DRecord* tr = fakeDraw2D(mtm->renderer);
            CHECK(tr && tr->scissorOn && tr->scissor[0] == 0 && tr->scissor[2] == 8 && tr->scissor[3] == 8);
            // 마스크는 그 부품만의 머티리얼(같은 텍스처의 다른 부품과 나누지 않음), 안 건 것은 나눔
            const Material* pm = plain->material.get();
            CHECK(pm && pm == plain2->material.get() && ms->material.get() != pm && ms2->material.get() != pm && ms->material.get() != ms2->material.get());
            const FakeDraw2DRecord* mr = fakeDraw2D(ms->material.get());
            CHECK(mr && mr->maskOn && mr->mask.channel == MaskChannel::RED && mr->mask.invert && !fakeDraw2D(pm));
            if (mr) {
                const vec2 u1 = mr->mask.maskUv(vec2(42, 36));
                CHECK(near(u1.x, 1.0f) && near(u1.y, 1.0f));
            }
            CHECK(fakeDraw2D(msh->material.get()) && fakeDraw2D(msh->material.get())->maskOn);
            // 빛 텍스처: LIT 애셋의 법선·정반사(높이 없음)
            const FakeDraw2DRecord* lr = fakeDraw2D(lit->material.get());
            CHECK(lr && lr->light[0] && !lr->light[1] && lr->light[2] && lr->light[0]->width() == 32);
        }
        else {
            CHECK(!ms->material.get());
        }
        // Light2D: 엔진 값으로, 노드 Transform2D 에 붙음
        const StageLight2D* l1 = part2<StageLight2D>(s, "l1");
        const StageLight2D* l2 = part2<StageLight2D>(s, "l2");
        CHECK(l1 && l2 && l1->light && l2->light);
        if (l1 && l1->light) {
            const SceneLight2D<>& L = *l1->light;
            CHECK(L.getType() == LightType::SPOT && L.getColor().y == 0.5f && L.getIntensity() == 2.0f && L.getRange() == 100.0f && L.getHeight() == 30.0f);
            CHECK(L.getInnerAngle() == 0.25f && L.getOuterAngle() == 0.5f && L.getElevation() == 0.75f && !L.getCastShadow() && L.getSourceRadius() == 3.0f);
        }
        if (l2 && l2->light) { CHECK(l2->light->getType() == LightType::POINT && l2->light->getCastShadow()); }
        const StageLighting2D* env = part2<StageLighting2D>(s, "env");
        CHECK(env && env->ambient.z == 0.5f && env->shadow == Shadow2DMode::HORIZON && env->heightMargin == 0.25f);
        a = s.write(reg);
        CHECK(a.find("\"mask\": \"@m\"") != String::NPOS && a.find("\"kind\": \"SPOT\"") != String::NPOS && a.find("\"shadow\": \"HORIZON\"") != String::NPOS);
    }
    reap();
    CHECK(ctx.stats().materials == 0);
    {
        // 다시 읽어 놓아도 같은 글
        fakeDraw2DReset();
        Stage s;
        CHECK(s.insert(Stage::NONE, 0, parseOk(a.cStr()), reg, &assets) != Stage::NONE && s.failures() == 0);
        CHECK(s.write(reg) == a);
    }
    reap();

    // 칸 오류: Mask2D 없는 노드·LIT 마스크(풀 머티리얼·렌더러 머티리얼)·가위 소수·음수·빛 값·환경광·여유 띠·마스크 크기·커스텀 형식 없음
    {
        Stage s;
        CHECK(s.loadSync(assets, "fxbad.yrstage", reg));
        CHECK(s.failures() == 12);
        if (s.failures() != 12) { std::printf("  fxbad failures %u\n", s.failures()); }
    }
    reap();
    CHECK(ctx.stats().materials == 0);
}

// ---------------------------------------------------------------- 블록을 장으로 옮기며 더한 칸(J2D-6)

static const char* const J2D6_STAGE = R"({ "stage": 1, "nodes": [
    { "key": "up", "parts": [ { "type": "Transform2D", "position": [3, 4], "direction": [0, -1] } ] },
    { "key": "tilt", "parts": [ { "type": "Transform2D", "rotation": 7, "direction": [0.6, 0.8] } ] },
    { "key": "turn", "parts": [ { "type": "Transform2D", "rotation": 7 } ] },
    { "key": "sp", "parts": [ { "type": "Sprite", "texture": "t/a.tex", "size": [4, 4], "angle": 0.5, "flipX": true } ] },
    { "key": "ns", "parts": [ { "type": "NineSlice", "texture": "t/a.tex", "size": [10, 10], "angle": 0.25 } ] },
    { "key": "sh", "parts": [ { "type": "Shape", "size": [10, 20], "pivot": [0, 0], "center": [1, 2], "angle": 0.3 } ] },
    { "key": "sh0", "parts": [ { "type": "Shape", "size": [10, 20] } ] },
    { "key": "still", "parts": [ { "type": "TileMap", "map": "m/level.tilemap", "animate": false } ] },
    { "key": "moving", "parts": [ { "type": "TileMap", "map": "m/level.tilemap" } ] },
    { "key": "mn", "parts": [ { "type": "Mask2D", "texture": "t/a.tex", "filter": "NEAREST" } ] },
    { "key": "ml", "parts": [ { "type": "Mask2D", "texture": "t/a.tex" } ] }
] })";

static const char* const J2D6_BAD = R"({ "stage": 1, "nodes": [
    { "key": "b1", "parts": [ { "type": "Transform2D", "direction": [1, 1] } ] },
    { "key": "b2", "parts": [ { "type": "Transform2D", "direction": [0.999, 0] } ] },
    { "key": "b3", "parts": [ { "type": "Transform2D", "direction": [1e39, 0] } ] },
    { "key": "b4", "parts": [ { "type": "Mask2D", "texture": "t/a.tex", "filter": "CUBIC" } ] },
    { "key": "b5", "parts": [ { "type": "TileMap", "map": "m/level.tilemap", "animate": 1 } ] },
    { "key": "ok", "parts": [ { "type": "Transform2D", "direction": [0.9995, 0] } ] }
] })";

static void checkJ2D6(const Stage& s, bool withPipeline) {
    // direction: 단위 복소수 그대로(각에서 셈하지 않음), 각은 atan2
    Transform2D<>* up = t2(s, "up");
    CHECK(up && up->getLocalRotation().re == 0.0f && up->getLocalRotation().im == -1.0f && up->getLocalPosition().x == 3.0f);
    Transform2D<>* tilt = t2(s, "tilt");   // 뒤에 온 direction 이 rotation 을 덮음
    CHECK(tilt && tilt->getLocalRotation().re == 0.6f && tilt->getLocalRotation().im == 0.8f);
    const StageTransform2D* tiltPart = part2<StageTransform2D>(s, "tilt");
    CHECK(tiltPart && tiltPart->angle == std::atan2(0.8f, 0.6f));
    // Sprite angle(flipX 와 함께), NineSlice angle
    const StageSprite2D* sp = part2<StageSprite2D>(s, "sp");
    const FakeDraw2DRecord* rs = sp ? fakeDraw2D(&sp->slot->batch) : nullptr;
    CHECK(rs && rs->sprite.angle == 0.5f && rs->sprite.size.x == -4.0f);
    const StageNineSlice2D* ns = part2<StageNineSlice2D>(s, "ns");
    const FakeDraw2DRecord* rn = ns ? fakeDraw2D(ns->renderer) : nullptr;
    CHECK(rn && rn->slice.angle == 0.25f && rn->slice.size.x == 10.0f);
    // Shape: 가운데 = (0.5 − pivot) × size + center, angle
    const StageShape2D* sh = part2<StageShape2D>(s, "sh");
    const FakeDraw2DRecord* rh = sh ? fakeDraw2D(sh->renderer) : nullptr;
    CHECK(rh && rh->shape.center.x == 6.0f && rh->shape.center.y == 12.0f && rh->shape.angle == 0.3f && rh->shape.halfSize.y == 10.0f);
    const StageShape2D* sh0 = part2<StageShape2D>(s, "sh0");
    const FakeDraw2DRecord* rh0 = sh0 ? fakeDraw2D(sh0->renderer) : nullptr;
    CHECK(rh0 && rh0->shape.center.x == 0.0f && rh0->shape.center.y == 0.0f && rh0->shape.angle == 0.0f);
    // TileMap animate
    StageTileMap2D* still = partLive<StageTileMap2D>(s, "still");
    StageTileMap2D* moving = partLive<StageTileMap2D>(s, "moving");
    CHECK(still && moving && !still->animate && moving->animate);
    if (withPipeline && still && moving) {
        const FakeDraw2DRecord* t0 = fakeDraw2D(still->renderer);
        const uint32_t before = t0 ? t0->ticks : 0;
        Updator::update(Duration::ms(16));
        const FakeDraw2DRecord* t1 = fakeDraw2D(still->renderer);
        const FakeDraw2DRecord* m1 = fakeDraw2D(moving->renderer);
        CHECK((t1 ? t1->ticks : 0) == before && m1 && m1->ticks > 0);
    }
    // Mask2D filter: NEAREST 면 받은 샘플러, LINEAR(기본)면 없음(텍스처 기본)
    const StageMask2D* mn = part2<StageMask2D>(s, "mn");
    const StageMask2D* ml = part2<StageMask2D>(s, "ml");
    CHECK(mn && ml && mn->filter == Filter::NEAREST && ml->filter == Filter::LINEAR);
    if (mn && ml) {
        const Sampler nearest;
        Mask2D a, b, c;
        CHECK(mn->build(&a, &nearest) && a.sampler == &nearest);
        CHECK(ml->build(&b, &nearest) && b.sampler == nullptr);
        CHECK(mn->build(&c) && c.sampler == nullptr);
    }
}

static void testJ2D6Fields(AssetManager& assets, const StageRegistry& reg, bool withPipeline) {
    String a;
    {
        fakeDraw2DReset();
        Stage s;
        CHECK(s.loadSync(assets, "j2d6.yrstage", reg) && s.failures() == 0);
        if (s.failures()) { std::printf("  j2d6 failures %u\n", s.failures()); }
        checkJ2D6(s, withPipeline);
        // 코드가 바꾼 회전은 direction 으로도 그대로
        Transform2D<>* turn = t2(s, "turn");
        a = s.write(reg);
        CHECK(a.find("\"direction\": [") != String::NPOS && a.find("\"animate\": false") != String::NPOS);   // 배열 값은 다시 읽어 checkJ2D6 이 봄
        CHECK(a.find("\"filter\": \"NEAREST\"") != String::NPOS && a.find("\"filter\": \"LINEAR\"") != String::NPOS);
        CHECK(a.find("\"rotation\": 7") != String::NPOS);   // turn: 쓴 글에 direction 이 함께 있어도 7
        if (turn) {
            const complex r7 = complex::rotation(7.0f);
            CHECK(turn->getLocalRotation().re == r7.re && turn->getLocalRotation().im == r7.im);
        }
    }
    reap();
    {
        // 다시 읽어 놓아도 같은 값·같은 글(rotation 7 과 그 direction 을 함께 읽어도 각은 7)
        fakeDraw2DReset();
        Stage s;
        CHECK(s.insert(Stage::NONE, 0, parseOk(a.cStr()), reg, &assets) != Stage::NONE && s.failures() == 0);
        checkJ2D6(s, withPipeline);
        const StageTransform2D* turn = part2<StageTransform2D>(s, "turn");
        CHECK(turn && turn->angle == 7.0f);
        const String b = s.write(reg);
        CHECK(b == a);
        if (b != a) { std::printf("--- a\n%s--- b\n%s", a.cStr(), b.cStr()); }
    }
    reap();
    {
        // 칸 오류: 길이가 1 에서 1e-3 넘게(둘)·유한하지 않음·모르는 필터 이름·불 아닌 animate. 0.9995 는 받음
        Stage s;
        CHECK(s.loadSync(assets, "j2d6bad.yrstage", reg));
        CHECK(s.failures() == 5);
        if (s.failures() != 5) { std::printf("  j2d6bad failures %u\n", s.failures()); }
        Transform2D<>* ok = t2(s, "ok");
        CHECK(ok && ok->getLocalRotation().re == 0.9995f);
        Transform2D<>* b1 = t2(s, "b1");
        CHECK(b1 && b1->getLocalRotation().re == 1.0f && b1->getLocalRotation().im == 0.0f);   // 거절: 기본 그대로
    }
    reap();
}

static void testCustomFormat(AssetManager& assets, bool withPipeline) {
    SpritePipeline pipe;
    StageScene2DContext ctx(nullptr, withPipeline ? &pipe : nullptr);
    StageRegistry reg;
    CHECK(ctx.registerParts<TestMaterial>(reg));
    const int created0 = g_fake2dCreated;
    {
        fakeDraw2DReset();
        Stage s;
        CHECK(s.loadSync(assets, "fxcustom.yrstage", reg));
        // e1 SpriteAnim·e2 그라디언트·e3 마스크·e4 TileMap 은 커스텀을 받지 않음
        CHECK(s.failures() == 4);
        if (s.failures() != 4) { std::printf("  custom failures %u\n", s.failures()); }
        const StageSprite2D* c1 = part2<StageSprite2D>(s, "c1");
        const StageSprite2D* c2 = part2<StageSprite2D>(s, "c2");
        const StageShape2D* c3 = part2<StageShape2D>(s, "c3");
        const StageSprite2D* c4 = part2<StageSprite2D>(s, "c4");
        CHECK(c1 && c2 && c3 && c4);
        if (c1 && c2 && c3 && c4) {
            // 커스텀은 애셋(M) 그대로 — 둘이 같은 경로면 같은 M, 짝 캐시를 거치지 않음
            CHECK(c1->material.custom && dynamic_cast<const TestMaterial*>(c1->material.custom) && c1->material.custom == c2->material.custom);
            CHECK(c1->material.get() == c1->material.custom && !c1->material.instance);
            CHECK(c3->material.custom && c3->material.custom != c1->material.custom);
            CHECK(!c4->material.custom && (c4->material.get() != nullptr) == withPipeline);
        }
        CHECK(g_fake2dCreated == created0 + (withPipeline ? 1 : 0));   // c4 의 빌트인 하나만
    }
    reap();
    CHECK(ctx.stats().materials == 0);
}

static void testDrawEditing(AssetManager& assets) {
    StageScene2DContext ctx(nullptr, nullptr);
    StageRegistry reg;
    reg.setEditing(true);
    CHECK(ctx.registerParts(reg) && ctx.editing());
    String a;
    {
        fakeDraw2DReset();
        Stage s;
        CHECK(s.loadSync(assets, "partsedit.yrstage", reg));
        CHECK(s.failures() == 0);   // 그릴 것이 비어도 붙음(편집 중간 상태)
        CHECK(part2<StageText2D>(s, "a") && part2<StageText2D>(s, "a")->slot->runs.empty());
        CHECK(partLive<StageTileMap2D>(s, "b") && !partLive<StageTileMap2D>(s, "b")->live);
        CHECK(part2<StagePolygon2D>(s, "e") && !fakeDraw2D(part2<StagePolygon2D>(s, "e")->renderer));
        a = s.write(reg);
    }
    reap();
    {
        Stage s;
        CHECK(s.insert(Stage::NONE, 0, parseOk(a.cStr()), reg, &assets) != Stage::NONE && s.failures() == 0 && s.write(reg) == a);
    }
    reap();
}

int main() {
    MemoryPack pack;
    pack.add(AssetType::STAGE, "draw.yrstage", DRAW_STAGE);
    pack.add(AssetType::STAGE, "bad.yrstage", BAD_STAGE);
    pack.add(AssetType::STAGE, "mixed.yrstage", MIXED_STAGE);
    pack.add(AssetType::STAGE, "two.yrstage", R"({ "stage": 1, "nodes": [
        { "key": "x", "parts": [ { "type": "TestDraw", "material": "m/red.yrmat2d" } ] },
        { "key": "y", "parts": [ { "type": "TestDraw", "material": "m/red.yrmat2d" } ] } ] })");
    pack.add(AssetType::MATERIAL_2D, "m/red.yrmat2d", R"({ "kind": "sprite", "color": [1, 0, 0, 1] })");
    pack.add(AssetType::MATERIAL_2D, "m/shape.yrmat2d", R"({ "kind": "shape", "mode": "LIT", "specular": [0.1, 0.2] })");
    pack.add(AssetType::MATERIAL_2D, "m/text.yrmat2d", R"({ "kind": "text", "snap": true })");
    pack.add(AssetType::MATERIAL_2D, "m/broken.yrmat2d", R"({ "kind": "sprite", "mode": "WHAT" })");
    pack.add(AssetType::MATERIAL_2D, "m/lit.yrmat2d", R"({ "kind": "sprite", "mode": "LIT", "color": [1, 0.5, 1, 1] })");
    pack.add(AssetType::STAGE, "parts.yrstage", PARTS_STAGE);
    pack.add(AssetType::STAGE, "partsbad.yrstage", PARTS_BAD);
    pack.add(AssetType::STAGE, "partsedit.yrstage", PARTS_EDITING);
    pack.add(AssetType::TEXTURE, "t/a.tex", "32 16");
    pack.add(AssetType::SPRITE_SHEET, "s/a.sheet", SHEET_A);
    pack.add(AssetType::SPRITE_ANIM, "s/hero.anim", ANIM_HERO);
    pack.add(AssetType::TILE_SET, "m/a.tileset", TILESET_A);
    pack.add(AssetType::TILE_MAP, "m/level.tilemap", TILEMAP_LEVEL);
    pack.add(AssetType::TILE_MAP, "m/high.tilemap", TILEMAP_HIGH);
    pack.add(AssetType::FONT, "f/a.yrfont", "font");
    pack.add(AssetType::FONT, "f/bad.yrfont", "bad");
    pack.add(AssetType::STAGE, "fx.yrstage", FX_STAGE);
    pack.add(AssetType::STAGE, "fxbad.yrstage", FX_BAD);
    pack.add(AssetType::STAGE, "fxcustom.yrstage", FX_CUSTOM);
    pack.add(AssetType::STAGE, "j2d6.yrstage", J2D6_STAGE);
    pack.add(AssetType::STAGE, "j2d6bad.yrstage", J2D6_BAD);
    pack.add(AssetType::MATERIAL_2D, "m/litn.yrmat2d", R"({ "kind": "sprite", "mode": "LIT", "normalTexture": "t/a.tex", "specularTexture": "t/a.tex" })");
    pack.add(AssetType::MATERIAL_2D, "m/littile.yrmat2d", R"({ "kind": "tile", "mode": "LIT" })");
    pack.add(AssetType::MATERIAL_2D, "m/custom.yrmat2d", R"({ "kind": "sprite", "custom": "m/c.mat" })");
    pack.add(AssetType::MATERIAL_2D, "m/customshape.yrmat2d", R"({ "kind": "shape", "custom": "m/d.mat" })");
    pack.add(AssetType::MATERIAL_2D, "m/customtile.yrmat2d", R"({ "kind": "tile", "custom": "m/c.mat" })");
    pack.add(AssetType::MATERIAL, "m/c.mat", "c");
    pack.add(AssetType::MATERIAL, "m/d.mat", "d");
    if (!pack.attach()) {
        std::printf("FAIL: attach pack\n");
        return 1;
    }

    testMaterialAsset();
    for (int round = 0; round < 2; ++round) {
        const bool withPipeline = round == 1;
        SpritePipeline pipe;   // 가짜 머티리얼은 파이프라인을 읽지 않음(만들지 않은 채로 넘김)
        StageScene2DContext ctx2(nullptr, withPipeline ? &pipe : nullptr);
        StageSceneContext ctx3(nullptr);
        StageRegistry reg;
        CHECK(ctx2.registerParts(reg) && ctx3.registerParts<TestMaterial>(reg) && registerTestDraw(reg, ctx2));
        CHECK(!ctx2.registerParts(reg));   // 이름 겹침
        CHECK(ctx2.pipeline() == (withPipeline ? &pipe : nullptr) && !ctx2.scene() && !ctx2.editing());
        {
            AssetManager assets(2);
            assets.addLoader<StageRecord>();
            assets.addLoader<Material2DAsset>();
            assets.addLoader<TestMaterial>();
            assets.addLoader<Texture>();
            assets.addLoader<SpriteSheet>();
            assets.addLoader<SpriteAnimation>();
            assets.addLoader<TileSet>();
            assets.addLoader<TileMap>();
            assets.addLoader<Font>();
            testTransformRoundtrip(reg, ctx2);
            testParentRule(reg, ctx2);
            testFieldErrors(reg);
            testMaterials(assets, reg, ctx2, withPipeline);
            testMixedStage(assets, reg, ctx3, ctx2);
            testRefMoves(ctx2);
            testDrawParts(assets, reg, ctx2, withPipeline);
            testPassParts(assets, reg, ctx2, withPipeline);
            testJ2D6Fields(assets, reg, withPipeline);
            testCustomFormat(assets, withPipeline);
            if (!withPipeline) { testDrawEditing(assets); }
        }
        reap();
        CHECK(ctx2.stats().transforms == 0 && ctx2.stats().materials == 0);
    }
    {
        // 편집 표식은 registerParts 때 기억
        StageScene2DContext ctx(nullptr, nullptr);
        StageRegistry reg;
        reg.setEditing(true);
        CHECK(ctx.registerParts(reg) && ctx.editing() && reg.find("Transform2D"));
    }

    std::printf("%s: %d checks, %d failed (scene2d)\n", g_failed ? "FAILED" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
