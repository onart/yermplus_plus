#ifndef YR_TILE_MAP_H_
#define YR_TILE_MAP_H_

// 2D 빌트인 타일맵(spec-31 OS2a): 직교 격자 위의 층 여럿을 청크마다 그리기 한 번으로 그립니다. 스프라이트(yr_sprite.h)와 같은 종류
// (SpritePipeline::pass())·세트 규약·좌표를 쓰므로 스프라이트·도형과 항목의 정렬 우선순위로 섞여 그려집니다(층 사이에 캐릭터를 끼움).
// 셰이더 모듈은 SpritePipeline 이 함께 듭니다(src/shaders/sprite/tile.vert·tile.frag, 공용 블록 tile_material.glsl).
//
//   두 층  데이터(그래픽스 없음, yr_tile_map_data.cpp): TileSet(균일 격자 아틀라스·애니 타일·충돌 종류), TileLayer(칸 배열·청크 더러움),
//          TileMap(공통 격자 + 층 목록·애니 시간·질의). 그리기: TileChunkBatch(청크 하나의 인스턴스) + TileMaterial(텍스처 × 색, 격자·
//          아틀라스·애니 치환 표 블록). 윗단: TileMapRenderer — 타일맵 하나의 모든 층·청크 항목을 든 빌트인 컴포넌트.
//          컴포넌트로는 Manager<TileMapRenderer, NEVER, 0, Reap::MarkOnly>(항목 주소를 씬이 들므로 옮기지 않는 정책만).
//   격자   직교만. 칸 (x, y) 의 지역 사각형은 origin + (x, y) × cellSize 부터 cellSize 만큼(y 아래). 칸 → 지역 좌표는 정점 셰이더의 한 식이라
//          이웃 칸이 비트로 같은 변을 나눕니다(틈·겹침 없음). 타일은 칸을 꽉 채워 늘려 그립니다.
//   칸     TileCell: u16 번호(0 = 빈 칸, 1 이상 = 타일셋의 번호 − 1 번째 타일) + 뒤집기 세 비트. 그림에 대한 차례는 대각(D, 왼위–오른아래
//          축으로 x·y 맞바꿈) → 가로(X) → 세로(Y)라 D|X 가 시계 방향 90°, D|Y 가 반시계 90°, X|Y 가 180° 입니다(Tiled 와 같음).
//          칸이 정사각형이 아니면 D 는 그림을 칸에 맞춰 늘립니다.
//   타일셋 텍스처(그리기에서 TileMaterial::setTexture) 위의 균일 격자: 바깥 여백 margin, 타일 크기 tileWidth × tileHeight, 사이 간격 spacing,
//          열 수 columns(텍셀). 번호 → uv 는 정점 셰이더가 식으로 셉니다(찾기 버퍼 없음).
//   청크   층을 chunkSize × chunkSize 칸으로 나눈 것(가장자리는 작음). 청크 하나가 RenderItem2D 하나·그리기 한 번이고, 빈 칸은 인스턴스가
//          없습니다. 항목의 지역 경계는 청크의 칸 사각형 전체라(타일이 바뀌어도 그대로) 씬 컬링이 안 보이는 청크를 뺍니다.
//          setTile 은 그 청크만 더럽히고 다음 refresh 에 그 청크만 다시 올립니다.
//   애니   타일셋에 바탕 번호 → 컷 목록(번호·머무는 ns, 되풀이) 표를 둡니다. 칸 인스턴스는 바뀌지 않고, 시간이 지나 컷이 바뀌면 층의
//          머티리얼 치환 표(균일 블록)만 다시 올립니다. 같은 바탕 번호의 칸은 모두 함께 움직입니다. 시간은 TileMap 하나에 하나입니다.
//   충돌   타일셋에 타일마다 충돌 종류 u8(0 = 없음, 뜻은 앱·§PH)를 둡니다. 애니 타일은 바탕 번호의 종류입니다. 모양·응답은 §PH 몫입니다
//          (src/physics TileMapCollider2D — 층의 editCount 가 바뀌면 다시 짓습니다. 타일셋 충돌 표를 고친 것은 감지하지 않습니다).
//   경계   TileMap::bounds 는 타일맵 지역 좌표입니다. 카메라 경계로 쓰려면 항목의 Transform 을 거친 뒤 CameraRig2D::setBounds 에 넘기십시오
//          (Transform 이 항등이면 그대로).
//   애셋   TILE_SET·TILE_MAP(spec-31 OS2b, JSON 텍스트를 팩에 그대로 담고 런타임에 읽음 — 굽지 않음).
//            { "texture": "t/ground.tex", "tile": [16, 16], "spacing": 1, "margin": 1, "columns": 8,
//              "animations": [ { "tile": 7, "frames": [ { "tile": 7, "ms": 100 }, { "tile": 12, "ms": 50 } ] } ],
//              "collision": { "3": 1, "4": 2 } }
//          타일셋: spacing·margin 기본 0, columns 가 없으면 텍스처 너비에 드는 만큼, 텍스처 크기는 의존 텍스처에서(묶을 때 setGrid).
//          ms 는 ns 로 반올림(최소 1 ns, SPRITE_ANIM 과 같음). 번호 범위는 묶을 때(타일 수가 그때 정해짐) 봅니다.
//            { "cell": [16, 16], "origin": [0, 0],
//              "layers": [ { "name": "ground", "tileset": "t/ground.tileset", "size": [64, 32], "chunk": 32, "priority": 0, "cells": "<base64>" } ] }
//          타일맵: origin·chunk·priority·cells·name 은 선택(없으면 (0, 0)·32·층 번호·빈 칸·빈 이름, 빈 이름이 아닌 이름은 겹치지 않음).
//          cells 는 TileCell(u16 번호 LE, u8 뒤집기 — 낮은 세 비트만, u8 0)을 행 우선으로 늘어놓은 바이트의 base64(표준 글자, = 채움,
//          빈칸 없음). 층마다 타일셋이 의존이고, 묶을 때 칸 번호가 그 타일셋 안인지 봅니다. 애셋은 읽기만 하므로 TileMapRenderer::setMap 이
//          편집용으로 복사하고 애셋 참조를 들어 타일셋·텍스처를 살려 둡니다.
//   샘플링 타일 사각형 밖으로 묶지 않습니다. LINEAR 로 늘리면 가장자리가 이웃 타일을 섞으니 픽셀 아트는 NEAREST 샘플러를 주십시오.
//   블렌드 SpriteMaterial 과 같습니다(SOLID·BLENDED, 곱하지 않은 알파).
//   스레드 전부 tick 스레드에서.
//
//   TileSet set;           set.setGrid(256, 256, 16, 16, 0, 0, 16);
//   TileMapRenderer r;     r.map.setCellSize(vec2(16, 16));
//   uint32_t l = r.map.addLayer(64, 64, &set);   r.map.layer(l).setTile(3, 4, TileCell{ 5 });
//   r.build(pipe);         r.material(l)->setTexture(&tex, &nearest);
//   for (uint32_t i = 0; i < r.itemCount(); ++i) { r.items()[i].source.attachTo(&tf); scene.add(&r.items()[i]); }
//   r.tick(dtNs);          // 매 tick(컴포넌트면 Manager 가)

#include "yr_sprite.h"
#include "../core/yr_asset_manager.h"
#include "../core/yr_string.h"
#include "../core/yr_unique_ptr.h"
#include "../math/yr_volume.h"

#include <cstddef>
#include <cstdint>

namespace yr {
    class Entity;
    class Texture;

    /// 뒤집기 비트(TileCell::flags). 머리말 "칸"의 차례로 적용합니다.
    constexpr uint8_t TILE_FLIP_X = 1;
    constexpr uint8_t TILE_FLIP_Y = 2;
    constexpr uint8_t TILE_FLIP_D = 4;

    /// 칸 하나: 번호(0 = 빈 칸) + 뒤집기 비트(TILE_FLIP_*).
    struct TileCell {
        uint16_t tile = 0;
        uint8_t flags = 0;
        uint8_t reserved = 0;
    };

    /// 애니 타일의 컷 하나.
    struct TileAnimFrame {
        /// 보일 번호(1 이상).
        uint16_t tile = 0;
        /// 머무는 시간(ns, 1 이상).
        uint64_t durationNs = 0;
    };

    /// 애니 타일 하나(TileSet::setAnimations 의 입력). 칸에 바탕 번호 tile 이 있으면 컷 목록을 되풀이해 보입니다.
    struct TileAnimation {
        /// 바탕 번호(1 이상, 타일셋 안). 한 타일셋 안에서 겹치지 않습니다.
        uint16_t tile = 0;
        const TileAnimFrame* frames = nullptr;
        uint32_t frameCount = 0;
    };

    /// 질의 결과 칸 하나.
    struct TileHit {
        uint32_t x = 0;
        uint32_t y = 0;
        TileCell cell;
        /// 바탕 번호의 충돌 종류.
        uint8_t collision = 0;
    };

    /// 타일셋(데이터): 균일 격자 아틀라스의 꼴, 애니 타일 표, 충돌 종류. 텍스처는 그리기 쪽(TileMaterial)에 줍니다.
    class TileSet {
    public:
        /// 애니 타일 수의 상한(칸 인스턴스의 표 번호가 8비트).
        static constexpr uint32_t MAX_ANIMATIONS = 255;

        /// 읽기·묶기 결과(실패의 세부 값: 낮은 8 비트가 Result, 그 위가 JSON 문법 오류의 줄).
        enum class Result : uint32_t {
            OK,
            /// JSON 문법 오류.
            JSON,
            /// 최상위가 객체가 아니거나 모르는 칸이 있음.
            NOT_OBJECT,
            /// texture 가 없거나 빈 글.
            NO_TEXTURE,
            /// tile·spacing·margin·columns 의 꼴이 틀림(tile 은 양의 정수 둘, 나머지는 0 이상 정수, columns 는 1 이상).
            BAD_GRID,
            /// animations 의 꼴이 틀림(번호는 1 이상 정수, ms 는 유한한 양수, 빈 컷 목록, 모르는 칸), 묶을 때 번호가 범위 밖·겹침·상한 넘음.
            BAD_ANIMATION,
            /// collision 의 꼴이 틀림(키는 1 이상 정수 글, 값은 0~255 정수), 묶을 때 번호가 범위 밖.
            BAD_COLLISION,
            /// 묶을 때: 텍스처가 없거나 격자가 텍스처에 안 들어감.
            TEXTURE,
        };

        /// 읽습니다(묶기 전 — 격자는 attachTexture 에서). 실패하면 out 을 비우고 line 이 있으면 JSON 문법 오류의 줄을 넣습니다.
        static Result parse(const char* text, size_t size, TileSet* out, uint32_t* line);
        /// 의존(텍스처 하나).
        void dependencies(Array<AssetId>* out) const;
        /// 텍스처(크기 width × height)로 격자를 정하고 애니·충돌 표를 넣습니다. 실패하면 그 Result(격자·표는 비워짐).
        Result attachTexture(const Texture* texture, uint32_t width, uint32_t height);
        /// 묶인 텍스처(없으면 nullptr). TileMapRenderer::build 가 머티리얼에 줍니다.
        const Texture* texture() const noexcept { return texture_; }
        /// 의존 핸들(텍스처를 살려 둠, 로더가 채움).
        UniquePtr<detail::ErasedRef> textureRef;

        TileSet() = default;
        TileSet(TileSet&&) noexcept = default;
        TileSet& operator=(TileSet&&) noexcept = default;
        TileSet(const TileSet&) = delete;
        TileSet& operator=(const TileSet&) = delete;

        /// 격자(텍셀): 텍스처 크기, 타일 크기, 사이 간격, 바깥 여백, 열 수. 타일 수는 텍스처에 들어가는 행 × 열입니다.
        /// 0 크기·텍스처에 한 칸도 안 들어감·열이 텍스처를 넘음은 알린 뒤 false(그대로). 애니·충돌 표는 비웁니다.
        bool setGrid(uint32_t textureWidth, uint32_t textureHeight, uint32_t tileWidth, uint32_t tileHeight, uint32_t spacing,
                     uint32_t margin, uint32_t columns);
        /// 애니 타일 표를 통째로 바꿉니다. 번호 범위 밖·바탕 겹침·빈 컷 목록·0 시간·상한 초과는 알린 뒤 false(그대로).
        bool setAnimations(const TileAnimation* animations, uint32_t count);
        /// 충돌 종류(타일 번호 1 ~ count 의 것, 나머지는 0). count 가 타일 수보다 크면 알린 뒤 false(그대로).
        bool setCollision(const uint8_t* kinds, uint32_t count);

        uint32_t textureWidth() const noexcept { return texW; }
        uint32_t textureHeight() const noexcept { return texH; }
        uint32_t tileWidth() const noexcept { return tileW; }
        uint32_t tileHeight() const noexcept { return tileH; }
        uint32_t spacing() const noexcept { return gap; }
        uint32_t margin() const noexcept { return edge; }
        uint32_t columns() const noexcept { return cols; }
        /// 타일 수(번호는 1 ~ tileCount).
        uint32_t tileCount() const noexcept { return count; }

        /// 번호의 충돌 종류(범위 밖·0 은 0).
        uint8_t collision(uint16_t tile) const noexcept;
        uint32_t animationCount() const noexcept { return uint32_t(anims.size()); }
        /// 바탕 번호의 애니 표 번호(없으면 NONE).
        static constexpr uint32_t NONE = ~0u;
        uint32_t animationOf(uint16_t tile) const noexcept;
        /// 표 번호 a 의 바탕 번호.
        uint16_t animationTile(uint32_t a) const noexcept { return a < anims.size() ? anims[a].tile : uint16_t(0); }
        /// 표 번호 a 가 시간 timeNs(되풀이)에 보이는 번호. 범위 밖은 0.
        uint16_t animatedTile(uint32_t a, uint64_t timeNs) const noexcept;

        /// 번호의 타일 사각형 uv(왼쪽 위 u0 v0, 오른쪽 아래 u1 v1). 범위 밖은 0.
        vec4 tileUv(uint16_t tile) const noexcept;
        /// 칸 c 의 타일을 칸 안 점 corner(0~1, (0, 0) = 왼쪽 위)에서 읽는 uv(뒤집기 반영) — 정점 셰이더와 같은 식(시험·도구용).
        vec2 cellUv(TileCell c, const vec2& corner) const noexcept;

    private:
        struct Anim {
            uint16_t tile;
            uint32_t first;
            uint32_t frameCount;
            uint64_t period;
        };
        Array<Anim> anims;
        Array<TileAnimFrame> frames;
        Array<uint8_t> animSlot;    // 번호 − 1 → 애니 표 번호 + 1(0 = 없음)
        Array<uint8_t> kinds;       // 번호 − 1 → 충돌 종류
        uint32_t texW = 0, texH = 0, tileW = 0, tileH = 0, gap = 0, edge = 0, cols = 0, count = 0;
        // 읽은 것(묶을 때 넣음).
        struct PendingAnim { uint16_t tile; uint32_t first; uint32_t frameCount; };
        String texturePath_;
        Array<PendingAnim> pendAnims;
        Array<TileAnimFrame> pendFrames;
        Array<uint16_t> pendKinds;   // (번호, 종류) 쌍을 납작하게
        uint32_t pendTileW = 0, pendTileH = 0, pendSpacing = 0, pendMargin = 0, pendColumns = 0;
        const Texture* texture_ = nullptr;
    };

    template<> struct AssetLoader<TileSet> {
        static constexpr AssetType TYPE = AssetType::TILE_SET;
        static constexpr bool HAS_DEPENDENCIES = true;
        using Staged = TileSet;
        static bool dependencies(const Array<uint8_t>& bytes, Array<AssetId>* out, uint32_t* detail) {
            TileSet s;
            uint32_t line = 0;
            const TileSet::Result r = TileSet::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), &s, &line);
            *detail = uint32_t(r) | (line << 8);
            if (r != TileSet::Result::OK) { return false; }
            s.dependencies(out);
            return true;
        }
        static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            uint32_t line = 0;
            const TileSet::Result r = TileSet::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), out, &line);
            *detail = uint32_t(r) | (line << 8);
            return r == TileSet::Result::OK;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>& deps, TileSet* out, uint32_t* detail) {
            *out = static_cast<TileSet&&>(staged);
            auto t = deps.template get<Texture>(0);
            const Texture* tex = t.get();
            const uint32_t w = tex ? tex->width() : 0, h = tex ? tex->height() : 0;
            if (tex) { out->textureRef = UniquePtr<detail::ErasedRef>(new detail::RefHolder<Texture, MT>(static_cast<decltype(t)&&>(t))); }
            const TileSet::Result r = out->attachTexture(tex, w, h);
            *detail = uint32_t(r);
            return r == TileSet::Result::OK;
        }
    };

    /// 층(데이터): 고정 크기 칸 배열(행 우선)과 청크 더러움. 타일셋·정렬 우선순위를 듭니다.
    class TileLayer {
    public:
        TileLayer() = default;
        TileLayer(TileLayer&&) noexcept = default;
        TileLayer& operator=(TileLayer&&) noexcept = default;
        TileLayer(const TileLayer&) = delete;
        TileLayer& operator=(const TileLayer&) = delete;

        /// 크기(칸)·청크 크기를 정합니다. 겹치는 칸은 남고 새 칸은 빕니다. 청크는 모두 더러워집니다. 0 크기·65535 넘는 크기·
        /// 청크 크기 0 이나 256 넘음은 알린 뒤 false(그대로).
        bool resize(uint32_t width, uint32_t height, uint32_t chunkSize = 32);
        uint32_t width() const noexcept { return w; }
        uint32_t height() const noexcept { return h; }
        uint32_t chunkSize() const noexcept { return chunk; }
        uint32_t chunksX() const noexcept { return cx; }
        uint32_t chunksY() const noexcept { return cy; }
        uint32_t chunkCount() const noexcept { return cx * cy; }

        /// 칸 값(범위 밖은 빈 칸).
        TileCell getTile(uint32_t x, uint32_t y) const noexcept;
        /// 칸 값을 바꾸고 그 청크를 더럽힙니다(같은 값이면 그대로). 범위 밖은 알린 뒤 false.
        bool setTile(uint32_t x, uint32_t y, TileCell c);
        /// 칸 전부(행 우선 width × height)를 바꿉니다. 청크는 모두 더러워집니다.
        bool setTiles(const TileCell* cells, uint32_t count);
        /// 칸 배열(행 우선).
        const TileCell* cells() const noexcept { return data.data(); }

        /// 청크 번호(행 우선 chunksX × chunksY)가 더러운지.
        bool isChunkDirty(uint32_t k) const noexcept { return k < dirty.size() && dirty[k] != 0; }
        uint32_t dirtyChunkCount() const noexcept { return dirtyCount; }
        void clearChunkDirty(uint32_t k) noexcept;
        void markAllDirty() noexcept;
        /// 칸·크기·타일셋이 바뀔 때마다 새로 받는 값(모든 층·복사본에 걸쳐 커지기만 하는 수 — 0 은 아직 안 고침). 그리기 더러움은
        /// refresh 가 지우므로, 다른 쓰는 쪽(2D 물리 타일 충돌, spec-52 PH4)은 이 값이 바뀌었는지로 다시 짓습니다.
        uint64_t editCount() const noexcept { return edits; }

        /// 그릴 타일셋(살아 있어야 함, 감지하지 않음). 바꾸면 모든 청크가 더러워집니다.
        void setTileSet(const TileSet* s) noexcept { if (s != set) { set = s; markAllDirty(); } }
        const TileSet* tileSet() const noexcept { return set; }
        /// 층 이름(찾기용, TileMap::findLayer).
        void setName(StringView n) { name_ = String(n.data(), n.size()); }
        StringView name() const noexcept { return StringView(name_.data(), name_.size()); }
        /// 이 층 항목들의 정렬 우선순위(작을수록 아래). 다음 refresh 에서 반영.
        void setSortPriority(int16_t p) noexcept { priority = p; }
        int16_t getSortPriority() const noexcept { return priority; }

    private:
        Array<TileCell> data;
        Array<uint8_t> dirty;
        String name_;
        const TileSet* set = nullptr;
        uint32_t w = 0, h = 0, chunk = 32, cx = 0, cy = 0, dirtyCount = 0;
        uint64_t edits = 0;
        int16_t priority = 0;
    };

    /// 타일맵(데이터): 공통 격자(칸 크기·원점, 지역 단위) + 층 목록 + 애니 시간 + 질의.
    class TileMap {
    public:
        /// 읽기·묶기 결과(실패의 세부 값은 TileSet 과 같은 꼴).
        enum class Result : uint32_t {
            OK,
            /// JSON 문법 오류.
            JSON,
            /// 최상위가 객체가 아니거나 모르는 칸이 있음.
            NOT_OBJECT,
            /// cell·origin 의 꼴이 틀림(cell 은 양의 유한한 수 둘, origin 은 유한한 수 둘).
            BAD_GRID,
            /// layers 가 없거나 층의 꼴이 틀림(tileset 빈 글, size 는 1~65535 정수 둘, chunk 1~256, priority int16, 모르는 칸).
            BAD_LAYER,
            /// 빈 이름이 아닌 층 이름이 겹침.
            DUPLICATE_LAYER,
            /// cells 가 base64 가 아니거나 길이가 칸 수 × 4 가 아님, 뒤집기에 쓰지 않는 비트·남는 바이트가 0 이 아님, 묶을 때 번호가 타일셋 밖.
            BAD_CELLS,
            /// 묶을 때: 타일셋이 없음.
            TILESET,
        };

        /// 읽습니다(묶기 전 — 층의 타일셋은 attachTileSets 에서). 실패하면 out 을 비우고 line 이 있으면 JSON 문법 오류의 줄을 넣습니다.
        static Result parse(const char* text, size_t size, TileMap* out, uint32_t* line);
        /// 의존(서로 다른 타일셋 경로마다 하나, 처음 나온 차례).
        void dependencies(Array<AssetId>* out) const;
        /// dependencies 차례의 타일셋들을 층에 물립니다.
        Result attachTileSets(const TileSet* const* sets, uint32_t count);
        /// 의존 핸들(타일셋을 살려 둠, 로더가 채움).
        Array<UniquePtr<detail::ErasedRef>> tileSetRefs;

        TileMap() = default;
        TileMap(TileMap&&) noexcept = default;
        TileMap& operator=(TileMap&&) noexcept = default;
        TileMap(const TileMap&) = delete;
        TileMap& operator=(const TileMap&) = delete;

        /// o 의 격자·층(칸·이름·우선순위·청크 크기·타일셋 포인터)을 복사합니다. 시간은 0, 의존 핸들은 복사하지 않습니다(o 의 타일셋이
        /// 살아 있어야 함). 층은 모두 더러움.
        void copyFrom(const TileMap& o);
        /// 이름이 name 인 첫 층(없거나 빈 이름이면 NONE).
        uint32_t findLayer(StringView name) const;

        /// 칸 크기(지역 단위, 양의 유한값 — 아니면 알린 뒤 false).
        bool setCellSize(const vec2& s);
        const vec2& getCellSize() const noexcept { return cell; }
        /// 칸 (0, 0) 의 왼쪽 위(지역). 유한하지 않으면 알린 뒤 false.
        bool setOrigin(const vec2& o);
        const vec2& getOrigin() const noexcept { return origin; }

        /// 층을 하나 더합니다(TileLayer::resize 와 같은 규칙, 우선순위는 층 번호). 실패는 NONE.
        static constexpr uint32_t NONE = ~0u;
        uint32_t addLayer(uint32_t width, uint32_t height, const TileSet* set, uint32_t chunkSize = 32);
        uint32_t layerCount() const noexcept { return uint32_t(layers.size()); }
        TileLayer& layer(uint32_t i) { return layers[i]; }
        const TileLayer& layer(uint32_t i) const { return layers[i]; }

        /// 애니 시간(ns).
        void advance(uint64_t dtNs) noexcept { time += dtNs; }
        void setTime(uint64_t t) noexcept { time = t; }
        uint64_t getTime() const noexcept { return time; }

        /// 모든 층의 칸 범위(nonEmptyOnly 면 빈 칸이 아닌 칸만)를 감싼 지역 AABB. 없으면 빈 AABB.
        AABB2D bounds(bool nonEmptyOnly = false) const;
        /// 지역 점이 놓인 층 layer 의 칸. 층 밖이면 false(x·y 그대로).
        bool cellAt(uint32_t layer, const vec2& p, uint32_t* x, uint32_t* y) const;
        /// 층 layer 에서 지역 사각형 r 과 넓이가 겹치는(변만 닿는 것은 빼고) 칸 가운데 충돌 종류가 minCollision 이상인 것.
        /// minCollision 0 이면 빈 칸까지 모두. 행 우선 차례로 out 에 capacity 개까지 쓰고, 찾은 전체 수를 돌려줍니다.
        uint32_t overlap(uint32_t layer, const AABB2D& r, TileHit* out, uint32_t capacity, uint8_t minCollision = 1) const;

    private:
        Array<TileLayer> layers;
        vec2 cell{ 16, 16 };
        vec2 origin{ 0, 0 };
        uint64_t time = 0;
        Array<String> tileSetPaths_;   // 읽은 것: 서로 다른 타일셋 경로
        Array<uint32_t> layerSet_;     // 층 → tileSetPaths_ 번호
    };

    template<> struct AssetLoader<TileMap> {
        static constexpr AssetType TYPE = AssetType::TILE_MAP;
        static constexpr bool HAS_DEPENDENCIES = true;
        using Staged = TileMap;
        static bool dependencies(const Array<uint8_t>& bytes, Array<AssetId>* out, uint32_t* detail) {
            TileMap m;
            uint32_t line = 0;
            const TileMap::Result r = TileMap::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), &m, &line);
            *detail = uint32_t(r) | (line << 8);
            if (r != TileMap::Result::OK) { return false; }
            m.dependencies(out);
            return true;
        }
        static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            uint32_t line = 0;
            const TileMap::Result r = TileMap::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), out, &line);
            *detail = uint32_t(r) | (line << 8);
            return r == TileMap::Result::OK;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>& deps, TileMap* out, uint32_t* detail) {
            *out = static_cast<TileMap&&>(staged);
            Array<const TileSet*> sets;
            for (size_t i = 0; i < deps.size(); ++i) {
                auto s = deps.template get<TileSet>(i);
                sets.pushBack(s.get());
                if (s.get()) { out->tileSetRefs.pushBack(UniquePtr<detail::ErasedRef>(new detail::RefHolder<TileSet, MT>(static_cast<decltype(s)&&>(s)))); }
            }
            const TileMap::Result r = out->attachTileSets(sets.data(), uint32_t(sets.size()));
            *detail = uint32_t(r);
            return r == TileMap::Result::OK;
        }
    };

    /// 타일 머티리얼: SpriteMaterial 과 같은 텍스처 × 색에, 정점 셰이더가 읽는 격자·아틀라스·애니 치환 표 블록을 더한 것.
    class TileMaterial : public Material {
    public:
        /// 블록의 애니 치환 표 칸 수(uvec4 하나에 넷).
        static constexpr uint32_t ANIM_VECTORS = 64;

        TileMaterial() = default;
        ~TileMaterial() = default;

        /// SpriteMaterial::create 와 같습니다.
        bool create(const SpritePipeline& pipeline, SpriteMode mode);
        bool isCreated() const noexcept { return static_cast<bool>(block); }
        SpriteMode getMode() const noexcept { return mode; }

        /// SpriteMaterial::setColor 와 같습니다.
        bool setColor(const vec4& c);
        const vec4& getColor() const noexcept { return data.color; }
        /// SpriteMaterial::setTexture 와 같습니다. 텍스처 크기는 타일셋(setGrid)의 것으로 봅니다.
        bool setTexture(const Texture* texture, const Sampler* sampler = nullptr);
        /// 격자: 타일셋 꼴, 칸 크기·원점(지역). 애니 표는 바탕 번호로 되돌립니다.
        bool setGrid(const TileSet& set, const vec2& cellSize, const vec2& origin);
        /// 애니 표 번호 a 마다 보일 번호 tiles[a](count ≤ TileSet::MAX_ANIMATIONS). 바뀐 것이 없으면 올리지 않습니다.
        bool setAnimationTiles(const uint16_t* tiles, uint32_t count);
        /// SpriteMaterial::setMask 와 같습니다(tile_mask 셰이더 변형).
        bool setMask(const Mask2D* m);
        const Mask2D* getMask() const noexcept { return maskOn ? &mask : nullptr; }
        /// LIT 모드의 빛 입력 텍스처(spec-32 HLa, scene/yr_light2d.h 머리말 "G 버퍼"): 법선(OpenGL 꼴 RGB)·높이(R)·스페큘러(R 거칠기·
        /// G 세기 배율). nullptr 이면 그 칸 없음(법선은 높이 기울기로 유도, 높이는 바닥만, 스페큘러는 setSpecular 값 그대로). 색 쪽 uv·
        /// 샘플러를 같이 씁니다(핸들 복사). 세트를 새로 만들고, 만들기 전이면 기억만 합니다. 세트 실패면 false(기억은 바뀜).
        bool setLightTextures(const Texture* normal, const Texture* height, const Texture* specular);
        /// LIT 높이(월드 단위) = base + 높이 텍스처 R × scale. 유한하지 않으면 알린 뒤 false(그대로 둠). 기본 0·1.
        bool setHeight(float base, float scale = 1.0f);
        /// LIT 스페큘러: 거칠기·세기(수직 반사율 F0, 둘 다 0~1 — 텍스처가 있으면 그 R·G 를 곱함). 범위 밖이면 알린 뒤 false. 기본 0.5·0.04.
        bool setSpecular(float roughness, float intensity);

    private:
        friend class TileMapRenderer;

    private:
        struct alignas(16) Block {
            vec4 color{ 1, 1, 1, 1 };
            vec4 grid{ 16, 16, 0, 0 };      // 칸 크기 xy, 원점 xy
            vec4 atlas{ 0, 0, 0, 0 };       // 첫 타일 왼쪽 위 uv, 한 칸 건너는 uv
            vec4 atlas2{ 0, 0, 1, 0 };      // 타일 uv 크기, 열 수, 0
            uint32_t anim[ANIM_VECTORS * 4] = {};
            vec4 mask[detail::MASK_VECTORS] = {};
            vec4 lit[2] = { { 0, 1, 0, 0 }, { 0.5f, 0.04f, 0, 0 } };   // LIT: (바닥, 배율, 높이 텍스처, 법선 텍스처), (거칠기, 세기, 0, 0)
        };
        bool upload();
        bool makeSet(ShaderResourceSet* out) const;
        bool applyPass();

        Texture white;
        Sampler defaultSampler;
        ShaderModule vertex, fragment, maskVertex, maskFragment, litVertex, litFragment;
        ScenePass kind;
        Texture litTextures[3];   // 법선·높이·스페큘러(LIT, 없으면 빈 핸들)
        Texture texture;
        Sampler sampler;
        Texture maskTexture;
        Sampler maskSampler;
        Mask2D mask;
        UniformBuffer block;
        Block data;
        SpriteMode mode = SpriteMode::BLENDED;
        bool maskOn = false;
    };

    /// 청크 하나의 묶음: 빈 칸이 아닌 칸을 인스턴스(칸 x·y·번호·뒤집기|애니 표 번호 << 8, u16 넷)로 들고 그리기 한 번에 그립니다.
    /// 복사하지 않습니다(옮기기는 됨). tick 스레드 전용.
    class TileChunkBatch {
    public:
        /// 인스턴스 하나의 바이트 수(셰이더 tile.vert 의 입력 uvec4 와 같은 꼴: u16 넷).
        static constexpr uint32_t INSTANCE_STRIDE = 8;

        TileChunkBatch() = default;
        ~TileChunkBatch() = default;
        TileChunkBatch(TileChunkBatch&&) noexcept = default;
        TileChunkBatch& operator=(TileChunkBatch&&) noexcept = default;
        TileChunkBatch(const TileChunkBatch&) = delete;
        TileChunkBatch& operator=(const TileChunkBatch&) = delete;

        /// 층 layer 의 청크 chunk 를 다시 만듭니다. 타일셋이 없으면 빈 묶음. 타일셋 범위 밖 번호는 (디버그에서 한 번 알린 뒤) 뺍니다.
        /// 경계는 그 청크의 칸 사각형 전체(cellSize·origin 지역)입니다. 메시를 만들지 못하면 false(이전 내용 그대로).
        bool update(const TileLayer& layer, uint32_t chunk, const vec2& cellSize, const vec2& origin);
        /// 항목에 기하·경계를 줍니다(update 할 때마다 다시 부르십시오).
        void apply(RenderItem2DBase* item) const;

        uint32_t count() const noexcept { return instanceCount; }
        uint32_t capacity() const noexcept { return instanceCapacity; }
        const AABB2D& bounds() const noexcept { return localBounds; }
        SceneGeometry geometry() const;

    private:
        Mesh instances;
        Array<uint16_t> staging;
        AABB2D localBounds;
        uint32_t instanceCount = 0;
        uint32_t instanceCapacity = 0;
    };

    /// 타일맵 컴포넌트(윗단): 타일맵 데이터와 층마다 머티리얼·청크 묶음·항목을 듭니다. 복사·이동하지 않습니다.
    /// 씬 등록·Transform 붙이기는 items() 에 직접 합니다(모든 항목이 같은 Transform 을 따르게 하십시오).
    class TileMapRenderer {
    public:
        /// 데이터(층 더하기·setTile·격자는 여기에 직접). 층 구성(수·크기·청크 크기)을 바꾸면 build 를 다시 부르십시오.
        TileMap map;

        TileMapRenderer() = default;
        ~TileMapRenderer() = default;
        TileMapRenderer(const TileMapRenderer&) = delete;
        TileMapRenderer& operator=(const TileMapRenderer&) = delete;

        /// 지금 층 구성으로 층마다 머티리얼(mode)과 청크 항목을 새로 만들고 모두 올립니다. 이전 항목은 버려져 씬에서 빠지니 items() 를
        /// 다시 등록하십시오. 이전 머티리얼의 텍스처·색은 같은 번호 층에 옮겨 주고, 옮길 텍스처가 없으면 층 타일셋의 텍스처(TileSet::texture)를
        /// 줍니다(샘플러는 setMap 의 것). 실패하면 false(만든 것은 버리고 이전 것 그대로).
        bool build(const SpritePipeline& pipeline, SpriteMode mode = SpriteMode::BLENDED);
        /// 애셋을 map 으로 복사(copyFrom, 편집용)하고 애셋 참조를 들어 타일셋·텍스처를 살려 둔 뒤 build 합니다. 층마다 머티리얼 텍스처는
        /// 그 타일셋의 텍스처, 샘플러는 sampler(nullptr 이면 텍스처 기본 — 픽셀 아트는 NEAREST 를 주십시오). 실패는 false.
        bool setMap(AssetRef<TileMap> asset, const SpritePipeline& pipeline, SpriteMode mode = SpriteMode::BLENDED, const Sampler* sampler = nullptr);
        /// setMap 으로 받은 애셋(없으면 nullptr).
        const TileMap* source() const noexcept { return asset.get(); }
        /// 더러운 청크·격자·애니 표·우선순위를 반영합니다. build 전이면 false. 층 구성이 build 때와 다르면 알린 뒤 false.
        bool refresh();
        /// 애니 시간을 dt(ns)만큼 진행하고 refresh.
        bool tick(uint64_t dtNs);
        /// Manager 가 프레임마다 부름(dt 는 ns).
        void update(size_t dtNs, const Entity&) { tick(uint64_t(dtNs)); }

        /// 모든 층의 청크 항목(층 차례, 층 안은 청크 행 우선). build 전이면 nullptr.
        RenderItem2D<>* items() noexcept { return itemArray.get(); }
        uint32_t itemCount() const noexcept { return totalItems; }
        /// 층 layer 의 첫 청크 항목(그 층의 청크 수는 map.layer(layer).chunkCount()). 범위 밖은 nullptr.
        RenderItem2D<>* layerItems(uint32_t layer) noexcept;
        /// 층 layer 의 머티리얼(텍스처·색은 여기에). 범위 밖은 nullptr.
        TileMaterial* material(uint32_t layer) noexcept;
        /// 모든 청크 항목의 가위 사각(RenderItem2DBase::setScissorRect, spec-31 OS3b). build 가 새로 만든 항목에도 이어 줍니다.
        void setScissorRect(int32_t x, int32_t y, uint32_t width, uint32_t height) noexcept;
        void clearScissorRect() noexcept;
        /// 청크 묶음(시험·도구용). 범위 밖은 nullptr.
        const TileChunkBatch* batch(uint32_t item) const noexcept;

    private:
        struct LayerState {
            uint32_t firstItem;
            uint32_t width, height, chunkSize;
            const TileSet* set;
            Array<uint16_t> animTiles;
        };
        AssetRef<TileMap> asset;
        Sampler sampler;
        ScissorRect2D scissor;
        bool scissorOn = false;
        UniquePtr<RenderItem2D<>[]> itemArray;
        UniquePtr<TileChunkBatch[]> batches;
        UniquePtr<TileMaterial[]> materials;
        Array<LayerState> states;
        uint32_t totalItems = 0;
        vec2 builtCell{ 0, 0 };
        vec2 builtOrigin{ 0, 0 };
        bool built = false;
    };
}

#endif // YR_TILE_MAP_H_
