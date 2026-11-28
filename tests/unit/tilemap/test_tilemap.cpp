// 타일맵 데이터(spec-31 OS2a, src/scene/yr_tile_map_data.cpp 의 TileSet·TileLayer·TileMap) 단위 시험. GPU 없음 — 그리기는 gpu/tilemap 이 봅니다.
// 본 것: 격자(타일 수·uv·거절), 뒤집기 여덟(귀퉁이 넷마다 D → X → Y 차례, 90°·180° 회전), 애니(컷 경계·되풀이·큰 시간·거절·표 번호),
// 충돌 종류, 층(크기 바꿈에 겹친 칸 남음·청크 수·더러움 세기·같은 값은 안 더럽힘·범위 밖), 타일맵(bounds 전체·빈 칸 뺀 것·빈 맵,
// cellAt 경계·밖, overlap 변만 닿음 뺌·minCollision·용량 넘음·넓이 없는 사각형, addLayer 우선순위).
#include "../../../src/scene/yr_tile_map.h"

#include <cstdint>
#include <cstdio>

using namespace yr;

namespace {
    int failures = 0;

    void expect(bool ok, const char* what) {
        if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
    }

    bool near(float a, float b) { return a - b < 1e-6f && b - a < 1e-6f; }
    bool near2(const vec2& v, float x, float y) { return near(v.x, x) && near(v.y, y); }

    constexpr uint64_t MS = 1000000ull;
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

    if (failures) { std::printf("tilemap: %d failure(s)\n", failures); return 1; }
    std::printf("tilemap: all passed\n");
    return 0;
}
