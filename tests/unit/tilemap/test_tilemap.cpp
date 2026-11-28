// 타일맵 데이터(spec-31 OS2a, src/scene/yr_tile_map_data.cpp 의 TileSet·TileLayer·TileMap) 단위 시험. GPU 없음 — 그리기는 gpu/tilemap 이 봅니다.
// 본 것: 격자(타일 수·uv·거절), 뒤집기 여덟(귀퉁이 넷마다 D → X → Y 차례, 90°·180° 회전), 애니(컷 경계·되풀이·큰 시간·거절·표 번호),
// 충돌 종류, 층(크기 바꿈에 겹친 칸 남음·청크 수·더러움 세기·같은 값은 안 더럽힘·범위 밖), 타일맵(bounds 전체·빈 칸 뺀 것·빈 맵,
// cellAt 경계·밖, overlap 변만 닿음 뺌·minCollision·용량 넘음·넓이 없는 사각형, addLayer 우선순위).
// OS2b 읽기: TILE_SET(열 자동·명시, 애니 ms → ns 반올림·최소 1 ns, 충돌, 의존, 거절 — 문법 줄·모르는 칸·격자·애니·충돌, 묶을 때 범위 밖·
// 격자가 텍스처 밖·텍스처 없음), TILE_MAP(층 셋·이름·우선순위 기본·청크·빈 층, base64 채움 둘·하나·없음, 의존 겹침 없앰, 묶기 —
// 수·없음·번호 범위 밖, 거절 — 글자·길이·쓰지 않는 비트·남는 바이트·이름 겹침·우선순위·청크·크기·모르는 칸·layers 없음·칸 크기), copyFrom·findLayer.
// 텍스처는 가짜 포인터로 묶습니다(attachTexture 는 포인터를 들기만 함).
#include "../../../src/scene/yr_tile_map.h"

#include <cstdint>
#include <cstdio>
#include <cstring>

using namespace yr;

namespace {
    int failures = 0;

    void expect(bool ok, const char* what) {
        if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
    }

    bool near(float a, float b) { return a - b < 1e-6f && b - a < 1e-6f; }
    bool near2(const vec2& v, float x, float y) { return near(v.x, x) && near(v.y, y); }

    constexpr uint64_t MS = 1000000ull;

    TileSet::Result setResult(const char* text, uint32_t* line = nullptr) {
        TileSet s;
        return TileSet::parse(text, std::strlen(text), &s, line);
    }
    TileMap::Result mapResult(const char* text) {
        TileMap m;
        return TileMap::parse(text, std::strlen(text), &m, nullptr);
    }
    bool sv(StringView a, const char* b) { return a.size() == std::strlen(b) && std::memcmp(a.data(), b, a.size()) == 0; }
}

int main() {
    // ---------------------------------------------------------------- 격자
    TileSet set;
    // 52×40, 타일 8×8, 간격 2, 여백 1, 열 5: 행 = 1 + (40 − 1 − 8) / 10 = 4 → 20 타일.
    expect(set.setGrid(52, 40, 8, 8, 2, 1, 5), "setGrid");
    expect(set.tileCount() == 20, "타일 수 20");
    {
        const vec4 a = set.tileUv(1), b = set.tileUv(7), z = set.tileUv(0), o = set.tileUv(21);
        expect(near(a.x, 1.0f / 52) && near(a.y, 1.0f / 40) && near(a.z, 9.0f / 52) && near(a.w, 9.0f / 40), "1 번 uv");
        // 7 번 = 행 1 열 1: 왼쪽 위 텍셀 (1 + 10, 1 + 10).
        expect(near(b.x, 11.0f / 52) && near(b.y, 11.0f / 40) && near(b.z, 19.0f / 52) && near(b.w, 19.0f / 40), "7 번 uv");
        expect(near(z.x, 0) && near(z.w, 0) && near(o.x, 0) && near(o.z, 0), "범위 밖 uv 0");
    }
    {
        TileSet bad;
        expect(!bad.setGrid(0, 40, 8, 8, 0, 0, 1), "0 크기 거절");
        expect(!bad.setGrid(52, 40, 8, 8, 2, 1, 6), "열이 텍스처를 넘음 거절");   // 1 + 48 + 10 = 59 > 52
        expect(!bad.setGrid(52, 6, 8, 8, 0, 0, 1), "한 행도 안 들어감 거절");
        expect(bad.tileCount() == 0, "거절 뒤 그대로");
        TileSet big;
        expect(big.setGrid(4096, 4096, 1, 1, 0, 0, 4096) && big.tileCount() == 65535, "타일 수 상한 65535");
    }

    // ---------------------------------------------------------------- 뒤집기
    {
        // 타일 1 의 uv 사각형 (1/52, 1/40)–(9/52, 9/40). 칸 왼쪽 위 귀퉁이 (0, 0) 이 읽는 그림 점(0~1):
        //   없음 (0,0), X (1,0), Y (0,1), XY (1,1), D (0,0), D|X (0,1) — 시계 90°: 화면 왼쪽 위 = 그림 왼쪽 아래, D|Y (1,0), D|X|Y (1,1).
        const float want[8][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 }, { 0, 0 }, { 0, 1 }, { 1, 0 }, { 1, 1 } };
        // 칸 오른쪽 위 귀퉁이 (1, 0): 없음 (1,0), X (0,0), Y (1,1), XY (0,1), D (0,1), D|X (0,0), D|Y (1,1), D|X|Y (1,0).
        const float wantR[8][2] = { { 1, 0 }, { 0, 0 }, { 1, 1 }, { 0, 1 }, { 0, 1 }, { 0, 0 }, { 1, 1 }, { 1, 0 } };
        bool ok = true;
        for (uint8_t f = 0; f < 8; ++f) {
            TileCell c;
            c.tile = 1;
            c.flags = f;
            const vec2 a = set.cellUv(c, vec2(0, 0)), b = set.cellUv(c, vec2(1, 0));
            ok = ok && near2(a, (1 + 8 * want[f][0]) / 52, (1 + 8 * want[f][1]) / 40);
            ok = ok && near2(b, (1 + 8 * wantR[f][0]) / 52, (1 + 8 * wantR[f][1]) / 40);
        }
        expect(ok, "뒤집기 여덟 귀퉁이");
        // D|X 가 시계 90°: 칸 귀퉁이 넷(왼위·오른위·오른아래·왼아래)이 그림의 왼아래·왼위·오른위·오른아래.
        TileCell r;
        r.tile = 1;
        r.flags = TILE_FLIP_D | TILE_FLIP_X;
        const vec2 q[4] = { set.cellUv(r, vec2(0, 0)), set.cellUv(r, vec2(1, 0)), set.cellUv(r, vec2(1, 1)), set.cellUv(r, vec2(0, 1)) };
        expect(near2(q[0], 1.0f / 52, 9.0f / 40) && near2(q[1], 1.0f / 52, 1.0f / 40) && near2(q[2], 9.0f / 52, 1.0f / 40) &&
               near2(q[3], 9.0f / 52, 9.0f / 40), "D|X = 시계 90°");
        r.flags = TILE_FLIP_X | TILE_FLIP_Y;
        expect(near2(set.cellUv(r, vec2(0, 0)), 9.0f / 52, 9.0f / 40), "X|Y = 180°");
    }

    // ---------------------------------------------------------------- 애니
    {
        const TileAnimFrame water[3] = { { 7, 100 * MS }, { 12, 50 * MS }, { 18, 100 * MS } };
        const TileAnimFrame torch[1] = { { 4, 30 * MS } };
        const TileAnimation anims[2] = { { 7, water, 3 }, { 3, torch, 1 } };
        expect(set.setAnimations(anims, 2), "setAnimations");
        expect(set.animationCount() == 2 && set.animationOf(7) == 0 && set.animationOf(3) == 1 && set.animationOf(12) == TileSet::NONE &&
               set.animationOf(0) == TileSet::NONE, "표 번호");
        expect(set.animationTile(0) == 7 && set.animationTile(1) == 3 && set.animationTile(2) == 0, "바탕 번호");
        expect(set.animatedTile(0, 0) == 7 && set.animatedTile(0, 100 * MS - 1) == 7 && set.animatedTile(0, 100 * MS) == 12 &&
               set.animatedTile(0, 150 * MS - 1) == 12 && set.animatedTile(0, 150 * MS) == 18 && set.animatedTile(0, 250 * MS - 1) == 18,
               "컷 경계");
        expect(set.animatedTile(0, 250 * MS) == 7 && set.animatedTile(0, 250 * MS * 1000 + 120 * MS) == 12, "되풀이");
        expect(set.animatedTile(0, UINT64_MAX) == set.animatedTile(0, UINT64_MAX % (250 * MS)), "큰 시간");
        expect(set.animatedTile(1, 12345 * MS) == 4 && set.animatedTile(2, 0) == 0, "컷 하나·범위 밖");

        const TileAnimFrame zero[1] = { { 2, 0 } };
        const TileAnimFrame outside[1] = { { 21, MS } };
        const TileAnimation badZero[1] = { { 2, zero, 1 } };
        const TileAnimation badTile[1] = { { 2, outside, 1 } };
        const TileAnimation badBase[1] = { { 21, torch, 1 } };
        const TileAnimation dup[2] = { { 5, torch, 1 }, { 5, torch, 1 } };
        const TileAnimation empty[1] = { { 5, torch, 0 } };
        expect(!set.setAnimations(badZero, 1) && !set.setAnimations(badTile, 1) && !set.setAnimations(badBase, 1) &&
               !set.setAnimations(dup, 2) && !set.setAnimations(empty, 1), "애니 거절");
        expect(set.animationCount() == 2 && set.animationOf(7) == 0, "거절 뒤 그대로");
        TileAnimation many[TileSet::MAX_ANIMATIONS + 1];
        expect(!set.setAnimations(many, TileSet::MAX_ANIMATIONS + 1), "상한 넘음 거절");
    }

    // ---------------------------------------------------------------- 충돌
    {
        const uint8_t kinds[5] = { 0, 1, 2, 0, 3 };
        expect(set.setCollision(kinds, 5), "setCollision");
        expect(set.collision(2) == 1 && set.collision(3) == 2 && set.collision(5) == 3 && set.collision(6) == 0 && set.collision(0) == 0 &&
               set.collision(99) == 0, "충돌 종류");
        uint8_t tooMany[21] = {};
        expect(!set.setCollision(tooMany, 21) && set.collision(2) == 1, "많음 거절·그대로");
    }

    // ---------------------------------------------------------------- 층
    {
        TileLayer l;
        expect(l.resize(10, 7, 4), "resize");
        expect(l.chunksX() == 3 && l.chunksY() == 2 && l.chunkCount() == 6 && l.dirtyChunkCount() == 6, "청크 수·처음 모두 더러움");
        for (uint32_t k = 0; k < 6; ++k) { l.clearChunkDirty(k); }
        expect(l.dirtyChunkCount() == 0, "더러움 지움");
        TileCell c;
        c.tile = 5;
        c.flags = TILE_FLIP_Y;
        expect(l.setTile(9, 6, c) && l.dirtyChunkCount() == 1 && l.isChunkDirty(5) && !l.isChunkDirty(0), "setTile 은 그 청크만");
        expect(l.setTile(9, 6, c) && l.dirtyChunkCount() == 1, "같은 값은 그대로");
        expect(l.setTile(8, 4, c) && l.dirtyChunkCount() == 1, "같은 청크 둘째 칸");
        expect(l.setTile(0, 0, c) && l.dirtyChunkCount() == 2 && l.isChunkDirty(0), "다른 청크");
        expect(!l.setTile(10, 0, c) && !l.setTile(0, 7, c), "범위 밖 거절");
        expect(l.getTile(9, 6).tile == 5 && l.getTile(9, 6).flags == TILE_FLIP_Y && l.getTile(10, 0).tile == 0, "getTile");
        l.clearChunkDirty(0);
        l.clearChunkDirty(0);
        expect(l.dirtyChunkCount() == 1, "두 번 지워도 하나");

        expect(l.resize(9, 8, 4) && l.getTile(0, 0).tile == 5 && l.getTile(8, 4).tile == 5 && l.getTile(8, 7).tile == 0 &&
               l.chunkCount() == 6 && l.dirtyChunkCount() == 6, "크기 바꿈에 겹친 칸 남음");
        expect(!l.resize(0, 1) && !l.resize(65536, 1) && !l.resize(4, 4, 0) && !l.resize(4, 4, 257) && l.width() == 9, "resize 거절");

        TileCell all[9 * 8];
        for (uint32_t i = 0; i < 72; ++i) { all[i].tile = uint16_t(i % 3); }
        expect(l.setTiles(all, 72) && l.getTile(2, 0).tile == 2 && l.getTile(0, 1).tile == 0, "setTiles");
        expect(!l.setTiles(all, 71), "setTiles 칸 수 거절");
    }

    // ---------------------------------------------------------------- 타일맵
    {
        TileMap m;
        expect(m.bounds().isEmpty(), "빈 맵 bounds");
        expect(m.setCellSize(vec2(16, 24)) && m.setOrigin(vec2(4, 6)), "격자");
        expect(!m.setCellSize(vec2(0, 1)) && !m.setCellSize(vec2(-1, 1)) && near2(m.getCellSize(), 16, 24), "칸 크기 거절");
        const uint32_t a = m.addLayer(10, 5, &set, 4), b = m.addLayer(3, 8, &set);
        expect(a == 0 && b == 1 && m.layerCount() == 2 && m.layer(1).getSortPriority() == 1 && m.layer(0).getSortPriority() == 0, "addLayer");
        expect(m.addLayer(0, 1, &set) == TileMap::NONE && m.layerCount() == 2, "addLayer 거절");
        {
            const AABB2D r = m.bounds();
            expect(near2(r.min, 4, 6) && near2(r.max, 4 + 160, 6 + 192), "bounds 전체(층 둘의 합)");
        }
        expect(m.bounds(true).isEmpty(), "빈 칸 뺀 bounds — 모두 빔");
        TileCell c;
        c.tile = 3;   // 충돌 2
        m.layer(0).setTile(2, 1, c);
        m.layer(0).setTile(7, 3, c);
        c.tile = 2;   // 충돌 1
        m.layer(0).setTile(3, 1, c);
        c.tile = 1;   // 충돌 0
        m.layer(0).setTile(4, 1, c);
        {
            const AABB2D r = m.bounds(true);
            expect(near2(r.min, 4 + 2 * 16, 6 + 24) && near2(r.max, 4 + 8 * 16, 6 + 4 * 24), "빈 칸 뺀 bounds");
        }

        uint32_t x = 99, y = 99;
        expect(m.cellAt(0, vec2(4, 6), &x, &y) && x == 0 && y == 0, "cellAt 원점");
        expect(m.cellAt(0, vec2(4 + 16, 6 + 24 - 0.001f), &x, &y) && x == 1 && y == 0, "cellAt 변(왼쪽 닫힘)");
        expect(!m.cellAt(0, vec2(3.9f, 10), &x, &y) && !m.cellAt(0, vec2(4 + 160, 10), &x, &y) && !m.cellAt(1, vec2(4 + 48, 10), &x, &y), "cellAt 밖");

        TileHit hits[8];
        // 칸 (2, 1)–(4, 1) 줄: 사각형 x [4+32, 4+80) 은 칸 2·3·4, y 가운데.
        uint32_t n = m.overlap(0, AABB2D(vec2(4 + 32, 6 + 30), vec2(4 + 80, 6 + 40)), hits, 8);
        expect(n == 2 && hits[0].x == 2 && hits[0].collision == 2 && hits[1].x == 3 && hits[1].collision == 1 && hits[0].cell.tile == 3, "overlap 충돌만(종류 0 뺌)");
        n = m.overlap(0, AABB2D(vec2(4 + 32, 6 + 30), vec2(4 + 80, 6 + 40)), hits, 8, 2);
        expect(n == 1 && hits[0].x == 2, "minCollision 2");
        n = m.overlap(0, AABB2D(vec2(4 + 48, 6 + 30), vec2(4 + 64, 6 + 40)), hits, 8);
        expect(n == 1 && hits[0].x == 3, "변만 닿는 칸 뺌(양쪽)");
        n = m.overlap(0, AABB2D(vec2(4 + 32, 6 + 24), vec2(4 + 64, 6 + 48)), hits, 8, 0);
        expect(n == 2 && hits[0].x == 2 && hits[0].y == 1 && hits[1].x == 3, "minCollision 0 = 빈 칸까지, y 변 닿음 뺌");
        n = m.overlap(0, AABB2D(vec2(-1000, -1000), vec2(1000, 1000)), hits, 1);
        expect(n == 3 && hits[0].x == 2 && hits[0].y == 1, "용량 넘음: 전체 수, 행 우선 첫 것");
        n = m.overlap(0, AABB2D(vec2(40, 40), vec2(40, 50)), hits, 8, 0);
        expect(n == 0 && m.overlap(0, AABB2D(), hits, 8, 0) == 0, "넓이 없는 사각형");
        n = m.overlap(0, AABB2D(vec2(-1000, -1000), vec2(1000, 1000)), nullptr, 0, 0);
        expect(n == 50, "세기만(capacity 0)");

        m.advance(5);
        m.advance(7);
        expect(m.getTime() == 12, "advance");
    }

    // ---------------------------------------------------------------- 읽기: TILE_SET
    const Texture* fakeTex = reinterpret_cast<const Texture*>(&failures);   // 들기만 함
    TileSet ta;
    {
        const char* A = R"({ "texture": "m/atlas.tex", "tile": [8, 8], "spacing": 2, "margin": 1,
            "animations": [ { "tile": 4, "frames": [ { "tile": 4, "ms": 60 }, { "tile": 11, "ms": 0.0000001 } ] } ],
            "collision": { "2": 1, "5": 3 } })";
        expect(TileSet::parse(A, std::strlen(A), &ta, nullptr) == TileSet::Result::OK, "TILE_SET 읽기");
        Array<AssetId> deps;
        ta.dependencies(&deps);
        expect(deps.size() == 1 && deps[0].type == AssetType::TEXTURE && sv(StringView(deps[0].path.data(), deps[0].path.size()), "m/atlas.tex"), "TILE_SET 의존");
        expect(ta.tileCount() == 0 && !ta.texture(), "묶기 전 격자 없음");
        expect(ta.attachTexture(fakeTex, 52, 40) == TileSet::Result::OK, "TILE_SET 묶기");
        expect(ta.columns() == 5 && ta.tileCount() == 20 && ta.texture() == fakeTex, "열 자동 5");
        expect(ta.animationOf(4) == 0 && ta.animatedTile(0, 60 * MS - 1) == 4 && ta.animatedTile(0, 60 * MS) == 11 && ta.animatedTile(0, 60 * MS + 1) == 4,
               "ms → ns, 아주 작은 ms 는 1 ns");
        expect(ta.collision(2) == 1 && ta.collision(5) == 3 && ta.collision(3) == 0, "충돌 읽기");

        TileSet tb;
        const char* B = R"({ "texture": "m/atlas.tex", "tile": [10, 10], "columns": 3 })";
        expect(TileSet::parse(B, std::strlen(B), &tb, nullptr) == TileSet::Result::OK && tb.attachTexture(fakeTex, 52, 40) == TileSet::Result::OK &&
               tb.columns() == 3 && tb.tileCount() == 12, "열 명시");
        expect(tb.attachTexture(nullptr, 52, 40) == TileSet::Result::TEXTURE && tb.tileCount() == 0 && !tb.texture(), "텍스처 없음");

        uint32_t line = 0;
        expect(setResult("{\n\"texture\": \"t\",\n\"tile\": [8, 8],\n}", &line) == TileSet::Result::JSON && line == 4, "문법 오류 줄");
        expect(setResult(R"({ "texture": "t", "tile": [8, 8], "x": 1 })") == TileSet::Result::NOT_OBJECT, "모르는 칸");
        expect(setResult(R"({ "tile": [8, 8] })") == TileSet::Result::NO_TEXTURE && setResult(R"({ "texture": "", "tile": [8, 8] })") == TileSet::Result::NO_TEXTURE,
               "texture 없음·빈 글");
        expect(setResult(R"({ "texture": "t", "tile": [0, 8] })") == TileSet::Result::BAD_GRID && setResult(R"({ "texture": "t" })") == TileSet::Result::BAD_GRID &&
               setResult(R"({ "texture": "t", "tile": [8, 8], "columns": 0 })") == TileSet::Result::BAD_GRID &&
               setResult(R"({ "texture": "t", "tile": [8, 8], "spacing": -1 })") == TileSet::Result::BAD_GRID &&
               setResult(R"({ "texture": "t", "tile": [8.5, 8] })") == TileSet::Result::BAD_GRID, "격자 거절");
        expect(setResult(R"({ "texture": "t", "tile": [8, 8], "animations": [ { "tile": 1, "frames": [] } ] })") == TileSet::Result::BAD_ANIMATION &&
               setResult(R"({ "texture": "t", "tile": [8, 8], "animations": [ { "tile": 1, "frames": [ { "tile": 1, "ms": 0 } ] } ] })") == TileSet::Result::BAD_ANIMATION &&
               setResult(R"({ "texture": "t", "tile": [8, 8], "animations": [ { "tile": 0, "frames": [ { "tile": 1, "ms": 5 } ] } ] })") == TileSet::Result::BAD_ANIMATION &&
               setResult(R"({ "texture": "t", "tile": [8, 8], "animations": [ { "tile": 1, "frames": [ { "tile": 1, "ms": 5, "x": 0 } ] } ] })") == TileSet::Result::BAD_ANIMATION,
               "애니 거절");
        expect(setResult(R"({ "texture": "t", "tile": [8, 8], "collision": { "a": 1 } })") == TileSet::Result::BAD_COLLISION &&
               setResult(R"({ "texture": "t", "tile": [8, 8], "collision": { "0": 1 } })") == TileSet::Result::BAD_COLLISION &&
               setResult(R"({ "texture": "t", "tile": [8, 8], "collision": { "1": 256 } })") == TileSet::Result::BAD_COLLISION &&
               setResult(R"({ "texture": "t", "tile": [8, 8], "collision": [1] })") == TileSet::Result::BAD_COLLISION, "충돌 거절");

        TileSet x;
        const char* X1 = R"({ "texture": "t", "tile": [8, 8], "animations": [ { "tile": 2, "frames": [ { "tile": 21, "ms": 5 } ] } ] })";
        expect(TileSet::parse(X1, std::strlen(X1), &x, nullptr) == TileSet::Result::OK && x.attachTexture(fakeTex, 40, 32) == TileSet::Result::BAD_ANIMATION &&
               x.tileCount() == 0, "묶을 때 애니 번호 범위 밖(5×4 = 20)");
        const char* X2 = R"({ "texture": "t", "tile": [8, 8], "animations": [ { "tile": 2, "frames": [ { "tile": 3, "ms": 5 } ] }, { "tile": 2, "frames": [ { "tile": 3, "ms": 5 } ] } ] })";
        expect(TileSet::parse(X2, std::strlen(X2), &x, nullptr) == TileSet::Result::OK && x.attachTexture(fakeTex, 40, 32) == TileSet::Result::BAD_ANIMATION, "묶을 때 바탕 겹침");
        const char* X3 = R"({ "texture": "t", "tile": [8, 8], "collision": { "21": 1 } })";
        expect(TileSet::parse(X3, std::strlen(X3), &x, nullptr) == TileSet::Result::OK && x.attachTexture(fakeTex, 40, 32) == TileSet::Result::BAD_COLLISION, "묶을 때 충돌 범위 밖");
        const char* X4 = R"({ "texture": "t", "tile": [64, 8] })";
        expect(TileSet::parse(X4, std::strlen(X4), &x, nullptr) == TileSet::Result::OK && x.attachTexture(fakeTex, 40, 32) == TileSet::Result::TEXTURE, "격자가 텍스처 밖");
        const char* X5 = R"({ "texture": "t", "tile": [8, 8], "columns": 6 })";
        expect(TileSet::parse(X5, std::strlen(X5), &x, nullptr) == TileSet::Result::OK && x.attachTexture(fakeTex, 40, 32) == TileSet::Result::TEXTURE, "열이 텍스처 밖");
    }

    // ---------------------------------------------------------------- 읽기: TILE_MAP
    {
        // ground 3×1 셀: (2, 뒤집기 5), 빈 칸, (20, 7) / deco 1×1: (1) — 채움 둘 / top 2×1: (3, 1)·(4, 2) — 채움 하나.
        const char* M = R"({ "cell": [16, 24], "origin": [4, 6], "layers": [
            { "name": "ground", "tileset": "m/a.tileset", "size": [3, 1], "chunk": 2, "cells": "AgAFAAAAAAAUAAcA" },
            { "name": "deco", "tileset": "m/b.tileset", "size": [1, 1], "priority": -3, "cells": "AQAAAA==" },
            { "tileset": "m/a.tileset", "size": [2, 1], "cells": "AwABAAQAAgA=" },
            { "name": "empty", "tileset": "m/b.tileset", "size": [4, 4] } ] })";
        TileMap m;
        expect(TileMap::parse(M, std::strlen(M), &m, nullptr) == TileMap::Result::OK, "TILE_MAP 읽기");
        expect(m.layerCount() == 4 && near2(m.getCellSize(), 16, 24) && near2(m.getOrigin(), 4, 6), "격자·층 수");
        const TileLayer& g = m.layer(0);
        expect(g.width() == 3 && g.height() == 1 && g.chunkSize() == 2 && g.chunkCount() == 2 && g.getSortPriority() == 0 && sv(g.name(), "ground"), "ground");
        expect(g.getTile(0, 0).tile == 2 && g.getTile(0, 0).flags == 5 && g.getTile(1, 0).tile == 0 && g.getTile(2, 0).tile == 20 && g.getTile(2, 0).flags == 7,
               "base64 채움 없음");
        expect(m.layer(1).getTile(0, 0).tile == 1 && m.layer(1).getSortPriority() == -3, "채움 둘·우선순위");
        expect(m.layer(2).getTile(0, 0).tile == 3 && m.layer(2).getTile(0, 0).flags == 1 && m.layer(2).getTile(1, 0).tile == 4 &&
               m.layer(2).getSortPriority() == 2 && m.layer(2).name().size() == 0 && m.layer(2).chunkSize() == 32, "채움 하나·기본 우선순위·청크");
        expect(m.layer(3).getTile(3, 3).tile == 0 && m.layer(3).getSortPriority() == 3, "빈 층");
        expect(m.findLayer("deco") == 1 && m.findLayer("empty") == 3 && m.findLayer("") == TileMap::NONE && m.findLayer("x") == TileMap::NONE, "findLayer");
        Array<AssetId> deps;
        m.dependencies(&deps);
        expect(deps.size() == 2 && deps[0].type == AssetType::TILE_SET && sv(StringView(deps[0].path.data(), deps[0].path.size()), "m/a.tileset") &&
               sv(StringView(deps[1].path.data(), deps[1].path.size()), "m/b.tileset"), "의존 겹침 없앰");

        TileSet tb;
        const char* B = R"({ "texture": "m/atlas.tex", "tile": [10, 10] })";
        expect(TileSet::parse(B, std::strlen(B), &tb, nullptr) == TileSet::Result::OK && tb.attachTexture(fakeTex, 52, 40) == TileSet::Result::OK, "타일셋 B");
        const TileSet* one[1] = { &ta };
        const TileSet* withNull[2] = { &ta, nullptr };
        const TileSet* two[2] = { &ta, &tb };
        expect(m.attachTileSets(one, 1) == TileMap::Result::TILESET && m.attachTileSets(withNull, 2) == TileMap::Result::TILESET, "묶기 수·없음 거절");
        expect(m.attachTileSets(two, 2) == TileMap::Result::OK && m.layer(0).tileSet() == &ta && m.layer(1).tileSet() == &tb && m.layer(2).tileSet() == &ta &&
               m.layer(3).tileSet() == &tb, "묶기");

        TileMap tiny;
        TileSet small;
        const char* S1 = R"({ "texture": "t", "tile": [8, 8] })";
        expect(TileSet::parse(S1, std::strlen(S1), &small, nullptr) == TileSet::Result::OK && small.attachTexture(fakeTex, 16, 8) == TileSet::Result::OK &&
               small.tileCount() == 2, "작은 타일셋(2)");
        const char* T1 = R"({ "cell": [8, 8], "layers": [ { "tileset": "s", "size": [1, 1], "cells": "AwABAAQAAgA=" } ] })";
        expect(TileMap::parse(T1, std::strlen(T1), &tiny, nullptr) == TileMap::Result::BAD_CELLS, "길이가 칸 수와 다름");
        const char* T2 = R"({ "cell": [8, 8], "layers": [ { "tileset": "s", "size": [1, 1], "cells": "FQAAAA==" } ] })";
        const TileSet* sm[1] = { &small };
        expect(TileMap::parse(T2, std::strlen(T2), &tiny, nullptr) == TileMap::Result::OK && tiny.attachTileSets(sm, 1) == TileMap::Result::BAD_CELLS,
               "묶을 때 번호 범위 밖");

        expect(mapResult(R"({ "cell": [8, 8], "layers": [ { "tileset": "s", "size": [1, 1], "cells": "AQAIAA==" } ] })") == TileMap::Result::BAD_CELLS &&
               mapResult(R"({ "cell": [8, 8], "layers": [ { "tileset": "s", "size": [1, 1], "cells": "AQAAAQ==" } ] })") == TileMap::Result::BAD_CELLS &&
               mapResult(R"({ "cell": [8, 8], "layers": [ { "tileset": "s", "size": [1, 1], "cells": "AQ*AAA==" } ] })") == TileMap::Result::BAD_CELLS &&
               mapResult(R"({ "cell": [8, 8], "layers": [ { "tileset": "s", "size": [1, 1], "cells": "AQAAAA=" } ] })") == TileMap::Result::BAD_CELLS &&
               mapResult(R"({ "cell": [8, 8], "layers": [ { "tileset": "s", "size": [1, 1], "cells": "AQ=AAA==" } ] })") == TileMap::Result::BAD_CELLS &&
               mapResult(R"({ "cell": [8, 8], "layers": [ { "tileset": "s", "size": [1, 1], "cells": 5 } ] })") == TileMap::Result::BAD_CELLS,
               "cells 거절(쓰지 않는 비트·남는 바이트·글자·길이·= 자리·종류)");
        expect(mapResult(R"({ "cell": [8, 8], "layers": [ { "name": "a", "tileset": "s", "size": [1, 1] }, { "name": "a", "tileset": "s", "size": [1, 1] } ] })") ==
               TileMap::Result::DUPLICATE_LAYER, "이름 겹침");
        expect(mapResult(R"({ "cell": [8, 8], "layers": [ { "name": "", "tileset": "s", "size": [1, 1] }, { "name": "", "tileset": "s", "size": [1, 1] } ] })") ==
               TileMap::Result::OK, "빈 이름은 겹쳐도 됨");
        expect(mapResult(R"({ "cell": [8, 8], "layers": [ { "tileset": "s", "size": [1, 1], "priority": 40000 } ] })") == TileMap::Result::BAD_LAYER &&
               mapResult(R"({ "cell": [8, 8], "layers": [ { "tileset": "s", "size": [1, 1], "chunk": 0 } ] })") == TileMap::Result::BAD_LAYER &&
               mapResult(R"({ "cell": [8, 8], "layers": [ { "tileset": "s", "size": [0, 1] } ] })") == TileMap::Result::BAD_LAYER &&
               mapResult(R"({ "cell": [8, 8], "layers": [ { "tileset": "", "size": [1, 1] } ] })") == TileMap::Result::BAD_LAYER &&
               mapResult(R"({ "cell": [8, 8], "layers": [ { "tileset": "s", "size": [1, 1], "x": 0 } ] })") == TileMap::Result::BAD_LAYER &&
               mapResult(R"({ "cell": [8, 8] })") == TileMap::Result::BAD_LAYER, "층 거절");
        expect(mapResult(R"({ "cell": [0, 8], "layers": [] })") == TileMap::Result::BAD_GRID && mapResult(R"({ "layers": [] })") == TileMap::Result::BAD_GRID &&
               mapResult(R"({ "cell": [8, 8], "origin": [1], "layers": [] })") == TileMap::Result::BAD_GRID &&
               mapResult(R"({ "cell": [8, 8], "layers": [], "z": 1 })") == TileMap::Result::NOT_OBJECT && mapResult("[]") == TileMap::Result::NOT_OBJECT &&
               mapResult("{") == TileMap::Result::JSON, "맵 거절");

        TileMap c;
        c.setTime(77);
        c.copyFrom(m);
        expect(c.layerCount() == 4 && c.getTime() == 0 && near2(c.getCellSize(), 16, 24) && c.layer(0).getTile(2, 0).tile == 20 && c.layer(2).tileSet() == &ta &&
               c.layer(1).getSortPriority() == -3 && c.findLayer("empty") == 3 && c.layer(0).dirtyChunkCount() == 2 && c.tileSetRefs.empty(), "copyFrom");
        c.layer(0).setTile(0, 0, TileCell());
        expect(m.layer(0).getTile(0, 0).tile == 2, "복사는 따로");
    }

    if (failures) { std::printf("tilemap: %d failure(s)\n", failures); return 1; }
    std::printf("tilemap: all passed\n");
    return 0;
}
