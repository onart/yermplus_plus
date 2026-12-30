// 이펙트 신호와 JSON 애셋(spec-68 FX1c, src/effect/yr_effect.cpp·yr_effect_asset.cpp) 단위 시험. GPU·팩 없음 — 시트는 손으로 묶습니다.
// 본 것: 신호가 프레임을 어떻게 쪼개도(반복 포함) 빠지거나 겹치지 않음·시각 0·끝·stop·상한, 정의를 바꾸면 처음부터, JSON 불꽃과 코드 불꽃의
// 잔상(FX1e): 찍는 간격(시간·거리)과 태어날 때의 모습·수명·최대 개수·그친 뒤 끝까지·다시 재생, 잔상 칸 읽기.
// 무늬(FX2b): 칸·속도·텍스처 의존과 묶기, 흐른 만큼의 정밀함.
// 파티클 열이 비트까지 같음, 흐름·녹음 칸과 텍스처 의존·묶기, 흐름 위상이 오래된 나이에서도 정밀함(FX1d), 모든 모듈·모양·값의 꼴을 쓴 JSON 이 코드와 같음, 거절의 이유와 자리, 시트 묶기, 뺀 빌드의 NOT_BUILT(YR_EFFECT 없이 지은 판).
#include "../../../src/effect/yr_effect_asset.h"
#if defined(YR_EFFECT)
#   include "../../../src/effect/yr_afterimage2d.h"
#endif
#include "../../../src/scene/yr_timeline.h"

#include <cmath>
#include <cstdio>
#include <cstring>

using namespace yr;

static int failures = 0;
static void expect(bool ok, const char* what) {
    if (ok) { return; }
    ++failures;
    std::printf("FAIL %s\n", what);
}

using R = EffectAsset::Result;

static R parse(const char* text, EffectAsset* out, String* where = nullptr, uint32_t* line = nullptr) {
    return EffectAsset::parse(text, std::strlen(text), out, line, where);
}

#if !defined(YR_EFFECT)

int main() {
    EffectAsset a;
    expect(parse(R"({"emitters":[{"name":"a","draw":{"type":"sprite"}}]})", &a) == R::NOT_BUILT, "뺀 빌드의 parse");
    Array<uint8_t> bytes;
    bytes.pushBack('{');
    bytes.pushBack('}');
    Array<AssetId> ids;
    uint32_t detail = 0;
    expect(!AssetLoader<EffectAsset>::dependencies(bytes, &ids, &detail) && detail == uint32_t(R::NOT_BUILT), "뺀 빌드의 로더");
    if (failures) { std::printf("%d failed\n", failures); return 1; }
    std::printf("effect asset (not built): all passed\n");
    return 0;
}

#else

namespace {
    constexpr uint64_t MS = 1000000ull;
    constexpr double RADIAN = 3.14159265358979323846 / 180.0;
    float degrees(double d) { return float(d * RADIAN); }

    const char* const FLAME = R"({
  "emitters": [{
    "name": "flame", "max": 64, "space": "world", "duration_ms": 1000, "loop": true,
    "spawn": { "rate": 60, "shape": { "type": "circle", "radius": 10 } },
    "start": {
      "life_ms": { "range": [500, 900] }, "direction_deg": { "range": [-100, -80] }, "speed": { "range": [60, 110] },
      "size": { "range": [28, 44] }, "rotation_deg": { "range": [0, 360] }
    },
    "modules": [
      { "type": "drag", "amount": 1.2 },
      { "type": "noise_wind", "strength": 40, "scale": 64 },
      { "type": "size_over_life", "scale": { "curve": [[0, 0.4], [0.2, 1], [1, 0]] } },
      { "type": "color_over_life", "color": { "curve": [   // 주석도 됨
        [0, [1, 0.9, 0.5, 1]], [0.5, [1, 0.4, 0.1, 0.8]], [1, [0.4, 0.1, 0.1, 0]] ] } }
    ],
    "draw": { "type": "sprite", "sheet": "fx/basic.sheet", "sprite": "soft", "additive": 1, "sort": "none" }
  }]
})";

    /// 두 정의를 같은 자리·dt 로 재생해 모든 열이 비트까지 같은지.
    bool same(const Effect& a, const Effect& b, uint32_t* seen) {
        EffectPlayer p[2];
        p[0].setEffect(&a);
        p[1].setEffect(&b);
        if (p[0].emitterCount() != p[1].emitterCount()) { return false; }
        for (EffectPlayer& x : p) { x.play(77); }
        *seen = 0;
        const uint64_t DT[] = { 16 * MS, 0, 7 * MS, 130 * MS, 33 * MS, 1 * MS };
        for (uint32_t f = 0; f < 90; ++f) {
            for (EffectPlayer& x : p) {
                x.setPosition(vec3(float(f) * 3.0f, float(f % 7) * 5.0f, 0));
                x.setAngle(float(f) * 0.05f);
                x.update(DT[f % 6]);
            }
            for (uint32_t e = 0; e < p[0].emitterCount(); ++e) {
                const EffectParticles &u = p[0].particles(e), &v = p[1].particles(e);
                if (u.count() != v.count() || u.capacity() != v.capacity()) { return false; }
                *seen += u.count();
                const size_t bytes = size_t(u.count()) * 4;
                for (uint32_t c = 0; c < uint32_t(EffectColumn::COUNT); ++c) {
                    if (std::memcmp(u.column(EffectColumn(c)), v.column(EffectColumn(c)), bytes)) { return false; }
                }
                if (std::memcmp(u.birth(), v.birth(), bytes) || std::memcmp(u.life(), v.life(), bytes) || std::memcmp(u.ordinal(), v.ordinal(), bytes)) { return false; }
            }
        }
        return true;
    }

    void flame() {
        EffectAsset a;
        String where;
        expect(parse(FLAME, &a, &where) == R::OK && where.empty(), "불꽃 읽기");
        EffectBuilder b;
        EffectEmitterDesc d;
        d.maxParticles = 64;
        d.loop = true;
        d.rate = 60;
        d.shape = EffectShape::CIRCLE;
        d.radius = 10;
        d.life = EffectValue::range(0.5f, 0.9f);
        d.direction = EffectValue::range(degrees(-100), degrees(-80));
        d.speed = EffectValue::range(60, 110);
        d.size = EffectValue::range(28, 44);
        d.rotation = EffectValue::range(0, degrees(360));
        d.additive = 1.0f;
        const uint32_t e = b.emitter(d);
        b.drag(e, 1.2f);
        b.noiseWind(e, vec3(40, 40, 0), 64);
        const EffectKey size[] = { { 0.0f, 0.4f }, { 0.2f, 1.0f }, { 1.0f, 0.0f } };
        b.sizeOverLife(e, EffectValue::curve(size, 3));
        const EffectKey color[] = { { 0.0f, vec4(1, 0.9f, 0.5f, 1) }, { 0.5f, vec4(1, 0.4f, 0.1f, 0.8f) }, { 1.0f, vec4(0.4f, 0.1f, 0.1f, 0) } };
        b.colorOverLife(e, EffectValue::curve(color, 3));
        Effect code;
        expect(b.build(&code) == EffectBuilder::Result::OK, "코드 불꽃");
        uint32_t seen = 0;
        expect(same(a.effect(), code, &seen) && seen > 1000, "JSON 불꽃 = 코드 불꽃");
        expect(a.effect().emitters()[0].id == timelineId("flame"), "이미터 id");
        expect(a.draws().size() == 1 && a.draws()[0].sheet == 0 && a.draws()[0].sprite.view() == StringView("soft") &&
               a.draws()[0].draw.sort == EffectSort::NONE && a.draws()[0].draw.spriteCount == 1 && !a.pausesOffscreen(), "불꽃 그리기");
        Array<AssetId> ids;
        a.dependencies(&ids);
        expect(ids.size() == 1 && ids[0].type == AssetType::SPRITE_SHEET && ids[0].path.view() == StringView("fx/basic.sheet"), "의존");
    }

    /// 모든 칸을 한 번씩: 기본값이 아닌 값으로 적고 코드와 견줍니다.
    void everyField() {
        const char* const TEXT = R"({
  "offscreen": "pause",
  "signals": [ { "name": "late", "ms": 400.5 }, { "name": "hit", "ms": 0 }, { "name": "hit", "ms": 100 } ],
  "emitters": [
    { "name": "a", "max": 90, "space": "local", "duration_ms": 700, "prewarm_ms": 120,
      "spawn": { "rate": 80, "per_distance": 0.25, "bursts": [ { "ms": 50, "count": 6 }, { "ms": 0, "count": 3 } ],
                 "shape": { "type": "cone", "center": [1, 2, 3], "radius": 12, "inner_radius": 4, "angle_deg": 30, "spread_deg": 50 } },
      "start": { "life_ms": { "curve": [[0, 300], [1, 900]] }, "speed": { "curves": [ [[0, 20], [1, 60]], [[0.5, 90]] ] },
                 "size": { "range": [[4, 6], [10, 12]] }, "rotation_deg": 15, "spin_deg": { "range": [-90, 90] },
                 "color": { "range": [[1, 0, 0, 1], [0, 1, 0.5, 0.5]] }, "user": [1, 2, 3, 4] },
      "modules": [
        { "type": "gravity", "force": [10, 200], "frame": "emitter" }, { "type": "speed_limit", "speed": 150 },
        { "type": "attract", "point": [5, 6], "strength": 70, "radius": 80, "frame": "world" },
        { "type": "vortex", "center": [7, 8], "strength": -60, "radius": 90 },
        { "type": "noise_wind", "strength": [30, 50], "scale": 40, "speed": 2 },
        { "type": "collide_plane", "point": [0, 40], "normal": [0, -2], "bounce": 0.5, "friction": 0.2, "particle_radius": 2, "frame": "world" },
        { "type": "collide_circle", "center": [20, 0], "radius": 100, "inside": true },
        { "type": "collide_box", "center": [-30, 0], "half": [10, 5], "angle_deg": 20, "kill": true },
        { "type": "rotation_over_life", "speed_deg": 45 }, { "type": "frame_over_life", "frame": { "curve": [[0, 0], [1, 3]] } },
        { "type": "dissolve_over_life", "amount": { "curve": [[0.5, 0], [1, 1]] } }, { "type": "size_over_life", "scale": [2, 0.5] } ],
      "draw": { "type": "sprite", "sheet": "s/one", "sprite": "b", "frames": 2, "additive": { "range": [0, 0.5] }, "sort": "back_to_front",
                "stretch": 0.05, "pivot": [0.25, 0.75], "priority": -3 } },
    { "name": "b", "spawn": { "rate": 30, "shape": { "type": "box", "half": [3, 4, 5] } }, "start": { "direction_deg": 90, "speed": 10 }, "draw": { "type": "sprite" } },
    { "name": "c", "spawn": { "rate": 30, "shape": { "type": "line", "end": [30, 40] } }, "draw": { "type": "sprite", "sheet": "s/two", "sprite": "a", "sort": "birth" } },
    { "name": "d", "spawn": { "rate": 30, "shape": { "type": "circle", "radius": 9, "inner_radius": 8, "outward": true } }, "start": { "speed": 10 },
      "modules": [ { "type": "gravity", "force": [0, 90] } ], "draw": { "type": "sprite", "sheet": "s/one", "sprite": "a" } },
    { "name": "e", "spawn": { "rate": 30, "shape": { "type": "point", "center": [1, 1] } }, "draw": { "type": "sprite" } }
  ]
})";
        EffectAsset a;
        String where;
        const R r = parse(TEXT, &a, &where);
        if (r != R::OK) { std::printf("FAIL 모든 칸: %s %s\n", EffectAsset::resultName(r), where.cStr()); ++failures; return; }

        EffectBuilder b;
        EffectEmitterDesc d;
        d.maxParticles = 90;
        d.space = EffectSpace::LOCAL;
        d.durationNs = 700 * MS;
        d.prewarmNs = 120 * MS;
        d.rate = 80;
        d.perDistance = 0.25f;
        d.shape = EffectShape::CONE;
        d.center = vec3(1, 2, 3);
        d.radius = 12;
        d.innerRadius = 4;
        d.angle = degrees(30);
        d.spread = degrees(50);
        const EffectKey life[] = { { 0.0f, 0.3f }, { 1.0f, 0.9f } };
        d.life = EffectValue::curve(life, 2);
        const EffectKey s0[] = { { 0.0f, 20.0f }, { 1.0f, 60.0f } }, s1[] = { { 0.5f, 90.0f } };
        d.speed = EffectValue::curves(s0, 2, s1, 1);
        d.size = EffectValue::range(vec4(4, 6, 0, 0), vec4(10, 12, 0, 0));
        d.rotation = degrees(15);
        d.spin = EffectValue::range(degrees(-90), degrees(90));
        d.color = EffectValue::range(vec4(1, 0, 0, 1), vec4(0, 1, 0.5f, 0.5f));
        d.user = vec4(1, 2, 3, 4);
        d.additive = EffectValue::range(0.0f, 0.5f);
        uint32_t e = b.emitter(d);
        b.burst(e, 0, 3);
        b.burst(e, 50 * MS, 6);
        b.force(e, vec3(10, 200, 0), EffectFrame::EMITTER);
        b.speedLimit(e, 150);
        b.attract(e, vec3(5, 6, 0), 70, 80, EffectFrame::WORLD);
        b.vortex(e, vec3(7, 8, 0), -60, 90);
        b.noiseWind(e, vec3(30, 50, 0), 40, 2);
        EffectBounce bounce;
        bounce.bounce = 0.5f;
        bounce.friction = 0.2f;
        bounce.radius = 2;
        bounce.frame = EffectFrame::WORLD;
        b.collidePlane(e, vec3(0, 40, 0), vec3(0, -2, 0), bounce);
        b.collideCircle(e, vec3(20, 0, 0), 100, true);
        EffectBounce kill;
        kill.kill = true;
        b.collideBox(e, vec3(-30, 0, 0), vec3(10, 5, 0), degrees(20), kill);
        b.rotationOverLife(e, degrees(45));
        const EffectKey frame[] = { { 0.0f, 0.0f }, { 1.0f, 3.0f } }, dissolve[] = { { 0.5f, 0.0f }, { 1.0f, 1.0f } };
        b.frameOverLife(e, EffectValue::curve(frame, 2));
        b.dissolveOverLife(e, EffectValue::curve(dissolve, 2));
        b.sizeOverLife(e, vec4(2, 0.5f, 0, 0));
        for (uint32_t i = 0; i < 4; ++i) {
            EffectEmitterDesc x;
            x.rate = 30;
            x.shape = i == 0 ? EffectShape::BOX : i == 1 ? EffectShape::LINE : i == 2 ? EffectShape::CIRCLE : EffectShape::POINT;
            if (i == 0) { x.half = vec3(3, 4, 5); x.direction = degrees(90); x.speed = 10.0f; }
            if (i == 1) { x.end = vec3(30, 40, 0); }
            if (i == 2) { x.radius = 9; x.innerRadius = 8; x.outward = true; x.speed = 10.0f; }
            if (i == 3) { x.center = vec3(1, 1, 0); }
            e = b.emitter(x);
            if (i == 2) { b.force(e, vec3(0, 90, 0)); }
        }
        Effect code;
        expect(b.build(&code) == EffectBuilder::Result::OK, "모든 칸의 코드");
        uint32_t seen = 0;
        expect(same(a.effect(), code, &seen) && seen > 1000, "모든 칸: JSON = 코드");

        const Array<EffectSignal>& s = a.effect().signals();
        expect(s.size() == 3 && s[0].timeNs == 0 && s[0].id == timelineId("hit") && s[1].timeNs == 100 * MS && s[2].timeNs == 400500000ull &&
               s[2].id == timelineId("late") && a.effect().signalPeriod() == 0, "신호 읽기(시각 순)");
        const Array<EffectAsset::Draw>& w = a.draws();
        expect(a.pausesOffscreen() && a.sheetCount() == 2 && w[0].sheet == 0 && w[1].sheet == EffectAsset::NONE && w[2].sheet == 1 && w[3].sheet == 0, "시트 번호");
        expect(w[0].draw.sort == EffectSort::BACK_TO_FRONT && w[2].draw.sort == EffectSort::BIRTH && w[0].draw.stretch == 0.05f &&
               w[0].draw.pivot.x == 0.25f && w[0].draw.pivot.y == 0.75f && w[0].priority == -3 && w[0].draw.spriteCount == 2, "그리기 칸");
    }

    void ribbon() {
        EffectAsset a;
        const char* text = R"({"emitters":[
            {"name":"trail","spawn":{"per_distance":0.1},"draw":{"type":"ribbon","trail":true,"smooth":3,"tile_px":40,"dissolve":{}}},
            {"name":"slash","draw":{"type":"ribbon","edge":[[0,-10],[2,-60]]}}]})";
        expect(EffectAsset::parse(text, std::strlen(text), &a, nullptr) == R::OK, "ribbon: 읽기");
        if (a.draws().size() != 2) { return; }
        const EffectAsset::Draw& t = a.draws()[0];
        const EffectEmitter& e = a.effect().emitters()[0];
        expect(t.ribbon && t.surface.strip && t.surface.dissolve && t.strip.trail && t.strip.smooth == 3 && t.strip.tile == 40.0f, "ribbon: 칸");
        expect(e.strip && !e.edged && e.size.low[1] == 16.0f, "ribbon: 이미터");
        const EffectAsset::Draw& s = a.draws()[1];
        const EffectEmitter& f = a.effect().emitters()[1];
        expect(s.ribbon && !s.strip.trail && s.strip.smooth == 4 && s.strip.tile == 0.0f, "ribbon: 기본값");
        expect(f.strip && f.edged && f.edgeA.y == -10.0f && f.edgeB.x == 2.0f && f.edgeB.y == -60.0f && f.size.low[1] == 1.0f, "ribbon: 칼자국은 배율 1");
    }

    void subEmitters() {
        EffectAsset a;
        const char* text = R"({"emitters":[
            {"name":"shell","draw":{"type":"sprite"},"sub_emitters":[
                {"on":"death","emitter":"star","count":12,"inherit_velocity":0.25,"inherit_color":0.5},
                {"on":"distance","emitter":"tail","per_distance":0.125},
                {"on":"collide","emitter":"star","count":2,"min_speed":80},{"on":"birth","emitter":"star","count":1}]},
            {"name":"tail","draw":{"type":"ribbon","trail":true}},
            {"name":"star","draw":{"type":"sprite"},"sub_emitters":[]}]})";
        expect(EffectAsset::parse(text, std::strlen(text), &a, nullptr) == R::OK, "sub_emitters: 읽기");
        const Array<EffectSubEmitter>& s = a.effect().subEmitters();
        if (s.size() != 4) { expect(false, "sub_emitters: 수"); return; }
        expect(s[0].on == EffectSubEvent::DEATH && s[0].emitter == 2 && s[0].count == 12 && s[0].inheritVelocity == 0.25f && s[0].inheritColor == 0.5f, "sub_emitters: 죽음");
        expect(s[1].on == EffectSubEvent::DISTANCE && s[1].emitter == 1 && s[1].perDistance == 0.125f && s[1].inheritColor == 0.0f, "sub_emitters: 거리");
        expect(s[2].on == EffectSubEvent::COLLIDE && s[2].minSpeed == 80.0f && s[2].count == 2 && s[3].on == EffectSubEvent::BIRTH && s[3].minSpeed == 50.0f, "sub_emitters: 부딪힘·태어남");
        const Array<EffectEmitter>& e = a.effect().emitters();
        expect(e[0].subCount == 4 && !e[0].child && e[1].child && e[2].child && e[2].subCount == 0, "sub_emitters: 이미터");
    }

    void beam() {
        EffectAsset a;
        const char* text = R"({"emitters":[
            {"name":"bolt","draw":{"type":"beam","end":[30,-40],"points":24,"jitter":12.5,"jitter_ms":80,"width_jitter":0.75,"smooth":2,"tile_px":16,"additive":1,"priority":3}},
            {"name":"laser","draw":{"type":"beam","end":[0,200],"scroll":{"patterns":[{"tile_px":[8,4],"speed":[16,0]}]}}}]})";
        expect(EffectAsset::parse(text, std::strlen(text), &a, nullptr) == R::OK, "beam: 읽기");
        if (a.draws().size() != 2) { return; }
        const EffectAsset::Draw& t = a.draws()[0];
        expect(t.ribbon && t.surface.strip && t.strip.beam && t.strip.end.x == 30.0f && t.strip.end.y == -40.0f && t.strip.points == 24 && t.strip.jitter == 12.5f &&
               t.strip.jitterNs == 80 * MS && t.strip.widthJitter == 0.75f && t.strip.smooth == 2 && t.strip.tile == 16.0f, "beam: 칸");
        const EffectAsset::Draw& l = a.draws()[1];
        expect(l.strip.beam && l.strip.points == 16 && l.strip.jitter == 0.0f && l.strip.widthJitter == 0.0f && l.strip.jitterNs == 50 * MS && l.strip.smooth == 1 &&
               l.surface.scroll.patternCount == 1 && l.strip.scrollRate.x == 2.0f, "beam: 기본값과 무늬");
        expect(!a.effect().emitters()[0].strip && !a.effect().emitters()[1].strip, "beam: 띠 이미터가 아님");
    }

    void scroll() {
        EffectAsset a;
        const char* text = R"({"emitters":[
            {"name":"quad","draw":{"type":"sprite","dissolve":{"texture":"n.tex"},"scroll":{"patterns":[
                {"texture":"p.tex","tile_px":[50,20],"speed":[-100,30]},{"texture":"n.tex","tile_px":[200,10],"speed":[0,-5]}],
                "distort":0.25,"gradient":[[0,[0,0,1,0]],[0.25,[0,1,1,0.5]],[1,[1,1,1,1]]]}}},
            {"name":"strip","draw":{"type":"ribbon","scroll":{"patterns":[{"tile_px":[8,4],"speed":[16,0]}]}}},
            {"name":"plain","draw":{"type":"sprite"}}]})";
        expect(EffectAsset::parse(text, std::strlen(text), &a, nullptr) == R::OK, "scroll: 읽기");
        if (a.draws().size() != 3) { return; }
        const EffectAsset::Draw& q = a.draws()[0];
        const EffectScroll2D& c = q.surface.scroll;
        expect(c.patternCount == 2 && c.patterns[0].tile.x == 50.0f && c.patterns[0].speed.y == 30.0f && c.patterns[1].tile.y == 10.0f && c.distort == 0.25f, "scroll: 무늬");
        expect(c.colorCount == 3 && c.stops[1] == 0.25f && c.colors[1].y == 1.0f && c.colors[1].w == 0.5f && c.colors[2].x == 1.0f, "scroll: 색 띠");
        const vec4 r = q.draw.scrollRate;
        expect(q.draw.scroll && r.x == -2.0f && r.y == 1.5f && r.z == 0.0f && r.w == -0.5f, "scroll: 속도");
        expect(a.textureCount() == 2 && q.dissolveTexture == 0 && q.patternTextures[0] == 1 && q.patternTextures[1] == 0, "scroll: 텍스처 의존(겹치지 않음)");
        const EffectAsset::Draw& s = a.draws()[1];
        expect(s.ribbon && s.surface.scroll.patternCount == 1 && s.strip.scrollRate.x == 2.0f && s.strip.scrollRate.z == 0.0f && s.patternTextures[0] == EffectAsset::NONE, "scroll: 띠");
        expect(!a.draws()[2].draw.scroll && !a.draws()[2].surface.scroll.patternCount, "scroll: 없으면 안 씀");
        alignas(8) static const unsigned char fake[16] = {};   // 주소만 씁니다
        const Texture* textures[2] = { reinterpret_cast<const Texture*>(fake), reinterpret_cast<const Texture*>(fake + 8) };
        expect(a.attachTextures(textures, 2) == R::OK && c.patterns[0].texture == textures[1] && c.patterns[1].texture == textures[0] && q.surface.dissolveTexture == textures[0], "scroll: 텍스처 묶기");

        // 흐른 만큼: [0, 1), 음의 속도는 거꾸로, 한 시간 뒤에도 한 프레임의 차이가 정밀함.
        const vec4 o = EffectScroll2D::offset(vec4(2, -2, 0.25f, 0), 1625 * MS);
        expect(o.x == 0.25f && o.y == 0.75f && o.z == 0.40625f && o.w == 0.0f, "scroll: 흐른 만큼");
        const uint64_t hour = 3600ull * 1000 * MS;
        const vec4 b = EffectScroll2D::offset(vec4(3, -3, 0.3f, 7), hour), e = EffectScroll2D::offset(vec4(3, -3, 0.3f, 7), hour + 16 * MS);
        expect(std::fabs(e.x - b.x - 0.048f) < 1e-5f && std::fabs(e.w - b.w - 0.112f) < 1e-5f && b.y >= 0.0f && b.y < 1.0f && e.y >= 0.0f && e.y < 1.0f &&
               std::fabs(e.y - 0.952f) < 1e-5f, "scroll: 한 시간 뒤");
    }

    void rejections() {
        // 이미터 하나의 앞뒤. %s 자리에 칸을 넣습니다.
        struct Case { const char* text; R want; const char* where; };
        const Case CASES[] = {
            { "{\n\"emitters\": [\n,]}", R::JSON, "" },
            { "[]", R::BAD_VALUE, "" },
            { "{}", R::MISSING, "emitters" },
            { R"({"emitters":[]})", R::MISSING, "emitters" },
            { R"({"emitters":{}})", R::BAD_VALUE, "emitters" },
            { R"({"emitter":[]})", R::UNKNOWN_FIELD, "emitter" },
            { R"({"offscreen":"stop","emitters":[]})", R::BAD_VALUE, "offscreen" },
            { R"({"emitters":[3]})", R::BAD_VALUE, "emitters[0]" },
            { R"({"emitters":[{"draw":{"type":"sprite"}}]})", R::MISSING, "emitters[0].name" },
            { R"({"emitters":[{"name":"","draw":{"type":"sprite"}}]})", R::BAD_VALUE, "emitters[0].name" },
            { R"({"emitters":[{"name":"a"}]})", R::MISSING, "emitters[0].draw" },
            { R"({"emitters":[{"name":"a","draw":{}}]})", R::MISSING, "emitters[0].draw.type" },
            { R"({"emitters":[{"name":"a","draw":{"type":"screen_distort","strength":1}}]})", R::UNKNOWN_DRAW, "emitters[0].draw.type" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","colour":1}}]})", R::UNKNOWN_FIELD, "emitters[0].draw.colour" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","sheet":"s"}}]})", R::MISSING, "emitters[0].draw.sprite" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","sprite":"s"}}]})", R::MISSING, "emitters[0].draw.sheet" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","sort":"front"}}]})", R::BAD_VALUE, "emitters[0].draw.sort" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","stretch":-1}}]})", R::BAD_VALUE, "emitters[0].draw.stretch" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","priority":40000}}]})", R::BAD_VALUE, "emitters[0].draw.priority" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite"}},{"name":"a","draw":{"type":"sprite"}}]})", R::NAME_COLLISION, "emitters[1].name" },
            { R"({"emitters":[{"name":"costarring","draw":{"type":"sprite"}},{"name":"liquid","draw":{"type":"sprite"}}]})", R::NAME_COLLISION, "emitters[1].name" },
            { R"({"emitters":[{"name":"a","max":0,"draw":{"type":"sprite"}}]})", R::BAD_VALUE, "emitters[0].max" },
            { R"({"emitters":[{"name":"a","max":1.5,"draw":{"type":"sprite"}}]})", R::BAD_VALUE, "emitters[0].max" },
            { R"({"emitters":[{"name":"a","loop":1,"draw":{"type":"sprite"}}]})", R::BAD_VALUE, "emitters[0].loop" },
            { R"({"emitters":[{"name":"a","duration_ms":0,"draw":{"type":"sprite"}}]})", R::BUILD, "emitters[0]" },
            { R"({"emitters":[{"name":"a","spawn":{"shape":{"type":"star"}},"draw":{"type":"sprite"}}]})", R::BAD_VALUE, "emitters[0].spawn.shape.type" },
            { R"({"emitters":[{"name":"a","spawn":{"shape":{"type":"box","radius":3}},"draw":{"type":"sprite"}}]})", R::UNKNOWN_FIELD, "emitters[0].spawn.shape.radius" },
            { R"({"emitters":[{"name":"a","spawn":{"bursts":[{"ms":1,"count":1},{"ms":2}]},"draw":{"type":"sprite"}}]})", R::MISSING, "emitters[0].spawn.bursts[1].count" },
            { R"({"emitters":[{"name":"a","spawn":{"bursts":[{"ms":1001,"count":1}]},"draw":{"type":"sprite"}}]})", R::BUILD, "emitters[0].spawn.bursts[0]" },
            { R"({"emitters":[{"name":"a","start":{"life":1},"draw":{"type":"sprite"}}]})", R::UNKNOWN_FIELD, "emitters[0].start.life" },
            { R"({"emitters":[{"name":"a","start":{"color":1},"draw":{"type":"sprite"}}]})", R::BAD_VALUE, "emitters[0].start.color" },
            { R"({"emitters":[{"name":"a","start":{"speed":[1,2]},"draw":{"type":"sprite"}}]})", R::BAD_VALUE, "emitters[0].start.speed" },
            { R"({"emitters":[{"name":"a","start":{"speed":{"range":[1,2],"curve":[[0,1]]}},"draw":{"type":"sprite"}}]})", R::BAD_VALUE, "emitters[0].start.speed" },
            { R"({"emitters":[{"name":"a","start":{"speed":{}},"draw":{"type":"sprite"}}]})", R::BAD_VALUE, "emitters[0].start.speed" },
            { R"({"emitters":[{"name":"a","start":{"speed":{"random":[1,2]}},"draw":{"type":"sprite"}}]})", R::UNKNOWN_FIELD, "emitters[0].start.speed.random" },
            { R"({"emitters":[{"name":"a","start":{"speed":{"range":[1]}},"draw":{"type":"sprite"}}]})", R::BAD_VALUE, "emitters[0].start.speed.range" },
            { R"({"emitters":[{"name":"a","start":{"speed":{"curve":[[0,1],[0,2]]}},"draw":{"type":"sprite"}}]})", R::BAD_VALUE, "emitters[0].start.speed.curve[1]" },
            { R"({"emitters":[{"name":"a","start":{"speed":{"curves":[[[0,1]],[[2,1]]]}},"draw":{"type":"sprite"}}]})", R::BAD_VALUE, "emitters[0].start.speed.curves[1][0]" },
            { R"({"emitters":[{"name":"a","start":{"life_ms":0},"draw":{"type":"sprite"}}]})", R::BUILD, "emitters[0]" },
            { R"({"emitters":[{"name":"a","start":{"speed":1e60},"draw":{"type":"sprite"}}]})", R::BAD_VALUE, "emitters[0].start.speed" },
            { R"({"emitters":[{"name":"a","modules":[{"type":"drag","amount":1},{"type":"warp"}],"draw":{"type":"sprite"}}]})", R::UNKNOWN_MODULE, "emitters[0].modules[1].type" },
            { R"({"emitters":[{"name":"a","modules":[{"amount":1}],"draw":{"type":"sprite"}}]})", R::MISSING, "emitters[0].modules[0].type" },
            { R"({"emitters":[{"name":"a","modules":[{"type":"noise_wind","strenght":1}],"draw":{"type":"sprite"}}]})", R::UNKNOWN_FIELD, "emitters[0].modules[0].strenght" },
            { R"({"emitters":[{"name":"a","modules":[{"type":"noise_wind","strength":1}],"draw":{"type":"sprite"}}]})", R::MISSING, "emitters[0].modules[0].scale" },
            { R"({"emitters":[{"name":"a","modules":[{"type":"drag","amount":-1}],"draw":{"type":"sprite"}}]})", R::BUILD, "emitters[0].modules[0]" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","flow":{"strength":1}}}]})", R::MISSING, "emitters[0].draw.flow.type" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","flow":{"type":"scroll"}}}]})", R::BAD_VALUE, "emitters[0].draw.flow.type" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","flow":{"type":"flipbook"}}}]})", R::MISSING, "emitters[0].draw.frames" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","sheet":"s","sprite":"a","frames":2,"flow":{"type":"flipbook","texture":"t"}}}]})", R::MISSING, "emitters[0].draw.flow.strength" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","sheet":"s","sprite":"a","frames":2,"flow":{"type":"flipbook","period_ms":5}}}]})", R::UNKNOWN_FIELD, "emitters[0].draw.flow.period_ms" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","flow":{"type":"map","strength":1}}}]})", R::MISSING, "emitters[0].draw.flow.period_ms" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","flow":{"type":"map","strength":1,"period_ms":0}}}]})", R::BAD_VALUE, "emitters[0].draw.flow.period_ms" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","flow":{"type":"map","period_ms":9}}}]})", R::MISSING, "emitters[0].draw.flow.strength" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","flow":3}}]})", R::BAD_VALUE, "emitters[0].draw.flow" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","dissolve":true}}]})", R::BAD_VALUE, "emitters[0].draw.dissolve" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","dissolve":{"amount":1}}}]})", R::UNKNOWN_FIELD, "emitters[0].draw.dissolve.amount" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","dissolve":{"softness":-1}}}]})", R::BAD_VALUE, "emitters[0].draw.dissolve.softness" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","dissolve":{"edge":-1}}}]})", R::BAD_VALUE, "emitters[0].draw.dissolve.edge" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","dissolve":{"edge_color":[1,1,1]}}}]})", R::BAD_VALUE, "emitters[0].draw.dissolve.edge_color" },
            { R"({"emitters":[{"name":"a","draw":{"type":"afterimage","sheet":"s"}}]})", R::UNKNOWN_FIELD, "emitters[0].draw.sheet" },
            { R"({"emitters":[{"name":"a","draw":{"type":"afterimage","flow":{"type":"flipbook"}}}]})", R::UNKNOWN_FIELD, "emitters[0].draw.flow" },
            { R"({"emitters":[{"name":"a","draw":{"type":"afterimage","silhouette":1}}]})", R::BAD_VALUE, "emitters[0].draw.silhouette" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","silhouette":true}}]})", R::UNKNOWN_FIELD, "emitters[0].draw.silhouette" },
            { R"({"emitters":[{"name":"a","space":"local","draw":{"type":"afterimage"}}]})", R::BAD_VALUE, "emitters[0].space" },
            { R"({"emitters":[{"name":"a","draw":{"type":"beam"}}]})", R::MISSING, "emitters[0].draw.end" },
            { R"({"emitters":[{"name":"a","draw":{"type":"beam","end":[1]}}]})", R::BAD_VALUE, "emitters[0].draw.end" },
            { R"({"emitters":[{"name":"a","draw":{"type":"beam","end":[1,0],"points":1}}]})", R::BAD_VALUE, "emitters[0].draw.points" },
            { R"({"emitters":[{"name":"a","draw":{"type":"beam","end":[1,0],"points":257}}]})", R::BAD_VALUE, "emitters[0].draw.points" },
            { R"({"emitters":[{"name":"a","draw":{"type":"beam","end":[1,0],"jitter":-1}}]})", R::BAD_VALUE, "emitters[0].draw.jitter" },
            { R"({"emitters":[{"name":"a","draw":{"type":"beam","end":[1,0],"jitter_ms":-5}}]})", R::BAD_VALUE, "emitters[0].draw.jitter_ms" },
            { R"({"emitters":[{"name":"a","draw":{"type":"beam","end":[1,0],"width_jitter":1.5}}]})", R::BAD_VALUE, "emitters[0].draw.width_jitter" },
            { R"({"emitters":[{"name":"a","draw":{"type":"beam","end":[1,0],"width_jitter":-0.1}}]})", R::BAD_VALUE, "emitters[0].draw.width_jitter" },
            { R"({"emitters":[{"name":"a","draw":{"type":"beam","end":[1,0],"trail":true}}]})", R::UNKNOWN_FIELD, "emitters[0].draw.trail" },
            { R"({"emitters":[{"name":"a","draw":{"type":"beam","end":[1,0],"edge":[[0,0],[1,1]]}}]})", R::UNKNOWN_FIELD, "emitters[0].draw.edge" },
            { R"({"emitters":[{"name":"a","draw":{"type":"ribbon","jitter":3}}]})", R::UNKNOWN_FIELD, "emitters[0].draw.jitter" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite"},"sub_emitters":3},{"name":"b","draw":{"type":"sprite"}}]})", R::BAD_VALUE, "emitters[0].sub_emitters" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite"},"sub_emitters":[3]},{"name":"b","draw":{"type":"sprite"}}]})", R::BAD_VALUE, "emitters[0].sub_emitters[0]" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite"},"sub_emitters":[{"emitter":"b","count":1}]},{"name":"b","draw":{"type":"sprite"}}]})", R::MISSING, "emitters[0].sub_emitters[0].on" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite"},"sub_emitters":[{"on":"dead","emitter":"b","count":1}]},{"name":"b","draw":{"type":"sprite"}}]})", R::BAD_VALUE, "emitters[0].sub_emitters[0].on" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite"},"sub_emitters":[{"on":"death","count":1}]},{"name":"b","draw":{"type":"sprite"}}]})", R::MISSING, "emitters[0].sub_emitters[0].emitter" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite"},"sub_emitters":[{"on":"death","emitter":"z","count":1}]},{"name":"b","draw":{"type":"sprite"}}]})", R::BAD_VALUE, "emitters[0].sub_emitters[0].emitter" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite"},"sub_emitters":[{"on":"death","emitter":"a","count":1}]},{"name":"b","draw":{"type":"sprite"}}]})", R::BAD_VALUE, "emitters[0].sub_emitters[0].emitter" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite"},"sub_emitters":[{"on":"death","emitter":"b"}]},{"name":"b","draw":{"type":"sprite"}}]})", R::MISSING, "emitters[0].sub_emitters[0].count" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite"},"sub_emitters":[{"on":"death","emitter":"b","count":0}]},{"name":"b","draw":{"type":"sprite"}}]})", R::BAD_VALUE, "emitters[0].sub_emitters[0].count" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite"},"sub_emitters":[{"on":"distance","emitter":"b"}]},{"name":"b","draw":{"type":"sprite"}}]})", R::MISSING, "emitters[0].sub_emitters[0].per_distance" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite"},"sub_emitters":[{"on":"distance","emitter":"b","per_distance":1,"count":1}]},{"name":"b","draw":{"type":"sprite"}}]})", R::UNKNOWN_FIELD, "emitters[0].sub_emitters[0].count" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite"},"sub_emitters":[{"on":"death","emitter":"b","count":1,"min_speed":1}]},{"name":"b","draw":{"type":"sprite"}}]})", R::UNKNOWN_FIELD, "emitters[0].sub_emitters[0].min_speed" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite"},"sub_emitters":[{"on":"death","emitter":"b","count":1},{"on":"birth","emitter":"b","count":1,"inherit_color":2}]},{"name":"b","draw":{"type":"sprite"}}]})", R::BUILD, "emitters[0].sub_emitters[1]" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite"},"sub_emitters":[{"on":"death","emitter":"b","count":1}]},{"name":"b","spawn":{"rate":3},"draw":{"type":"sprite"}}]})", R::BUILD, "emitters[0].sub_emitters[0]" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite"},"sub_emitters":[{"on":"death","emitter":"b","count":1}]},{"name":"b","draw":{"type":"ribbon"}}]})", R::BUILD, "emitters[0].sub_emitters[0]" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","scroll":3}}]})", R::BAD_VALUE, "emitters[0].draw.scroll" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","scroll":{}}}]})", R::MISSING, "emitters[0].draw.scroll.patterns" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","scroll":{"patterns":[]}}}]})", R::BAD_VALUE, "emitters[0].draw.scroll.patterns" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","scroll":{"patterns":[{"tile_px":[8,8]},{"tile_px":[8,8]},{"tile_px":[8,8]}]}}}]})", R::BAD_VALUE, "emitters[0].draw.scroll.patterns" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","scroll":{"patterns":[{}]}}}]})", R::MISSING, "emitters[0].draw.scroll.patterns[0].tile_px" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","scroll":{"patterns":[{"tile_px":[8,8]},{"tile_px":[8,0]}]}}}]})", R::BAD_VALUE, "emitters[0].draw.scroll.patterns[1].tile_px" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","scroll":{"patterns":[{"tile_px":[8,8],"sped":[1,0]}]}}}]})", R::UNKNOWN_FIELD, "emitters[0].draw.scroll.patterns[0].sped" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","scroll":{"patterns":[{"tile_px":[8,8]}],"gradient":[[0,[1,1,1,1]]]}}}]})", R::BAD_VALUE, "emitters[0].draw.scroll.gradient" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","scroll":{"patterns":[{"tile_px":[8,8]}],"gradient":[]}}}]})", R::BAD_VALUE, "emitters[0].draw.scroll.gradient" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","scroll":{"patterns":[{"tile_px":[8,8]}],"gradient":[[0.5,[1,1,1,1]],[0.5,[1,1,1,1]]]}}}]})", R::BAD_VALUE, "emitters[0].draw.scroll.gradient[1]" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","flow":{"type":"map","strength":1,"period_ms":100},"scroll":{"patterns":[{"tile_px":[8,8]}]}}}]})", R::BAD_VALUE, "emitters[0].draw.scroll" },
            { R"({"emitters":[{"name":"a","draw":{"type":"afterimage","scroll":{"patterns":[{"tile_px":[8,8]}]}}}]})", R::UNKNOWN_FIELD, "emitters[0].draw.scroll" },
            { R"({"emitters":[{"name":"a","draw":{"type":"ribbon","stretch":1}}]})", R::UNKNOWN_FIELD, "emitters[0].draw.stretch" },
            { R"({"emitters":[{"name":"a","draw":{"type":"ribbon","flow":{"type":"map"}}}]})", R::UNKNOWN_FIELD, "emitters[0].draw.flow" },
            { R"({"emitters":[{"name":"a","draw":{"type":"sprite","trail":true}}]})", R::UNKNOWN_FIELD, "emitters[0].draw.trail" },
            { R"({"emitters":[{"name":"a","draw":{"type":"ribbon","smooth":0}}]})", R::BAD_VALUE, "emitters[0].draw.smooth" },
            { R"({"emitters":[{"name":"a","draw":{"type":"ribbon","smooth":17}}]})", R::BAD_VALUE, "emitters[0].draw.smooth" },
            { R"({"emitters":[{"name":"a","draw":{"type":"ribbon","tile_px":-1}}]})", R::BAD_VALUE, "emitters[0].draw.tile_px" },
            { R"({"emitters":[{"name":"a","draw":{"type":"ribbon","edge":[[0,1]]}}]})", R::BAD_VALUE, "emitters[0].draw.edge" },
            { R"({"emitters":[{"name":"a","draw":{"type":"ribbon","edge":[[0,1],3]}}]})", R::BAD_VALUE, "emitters[0].draw.edge[1]" },
            { R"({"emitters":[{"name":"a","draw":{"type":"ribbon","edge":[[0,1],[0,1]]}}]})", R::BUILD, "emitters[0]" },
            { R"({"signals":[{"name":"x"}],"emitters":[{"name":"a","draw":{"type":"sprite"}}]})", R::MISSING, "signals[0].ms" },
            { R"({"signals":[{"name":"x","ms":-1}],"emitters":[{"name":"a","draw":{"type":"sprite"}}]})", R::BAD_VALUE, "signals[0].ms" },
            { R"({"signals":[{"name":"costarring","ms":0},{"name":"liquid","ms":0}],"emitters":[{"name":"a","draw":{"type":"sprite"}}]})", R::NAME_COLLISION, "signals[1].name" },
            { R"({"signals":[{"name":"x","ms":1001}],"emitters":[{"name":"a","loop":true,"draw":{"type":"sprite"}}]})", R::BUILD, "signals" },
        };
        for (const Case& c : CASES) {
            EffectAsset a;
            String where;
            uint32_t line = 7;
            const R r = parse(c.text, &a, &where, &line);
            if (r != c.want || where.view() != StringView(c.where) || !a.effect().emitters().empty() || line != (r == R::JSON ? 3u : 0u) ||
                (r == R::BUILD) != (a.builderResult() != EffectBuilder::Result::OK)) {
                std::printf("FAIL 거절 %s: %s '%s' line %u\n", c.text, EffectAsset::resultName(r), where.cStr(), line);
                ++failures;
            }
        }
        // 로더의 세부 값.
        const char* const LATE = R"({"signals":[{"name":"x","ms":1001}],"emitters":[{"name":"a","loop":true,"draw":{"type":"sprite"}}]})";
        Array<uint8_t> bytes;
        bytes.assign(reinterpret_cast<const uint8_t*>(LATE), std::strlen(LATE));
        EffectAsset a;
        uint32_t detail = 0;
        expect(!AssetLoader<EffectAsset>::decode(std::move(bytes), &a, &detail) &&
               detail == (uint32_t(R::BUILD) | (uint32_t(EffectBuilder::Result::SIGNAL) << 8)), "로더의 세부 값");
    }

    /// 흐름·녹음(FX1d): 칸 읽기, 텍스처 의존과 묶기, 위상.
    void surfaces() {
        const char* const TEXT = R"({"emitters":[
          {"name":"a","draw":{"type":"sprite","sheet":"s","sprite":"a","frames":2,"flow":{"type":"flipbook","texture":"t/move","strength":0.25}}},
          {"name":"b","draw":{"type":"sprite","flow":{"type":"map","texture":"t/swirl","strength":-0.5,"period_ms":1500,"scale":3},
            "dissolve":{"texture":"t/move","scale":2,"softness":0,"edge":0.125,"edge_color":[1,0.5,0.25,0.75]}}},
          {"name":"c","draw":{"type":"sprite","sheet":"s","sprite":"a","frames":2,"flow":{"type":"flipbook"},"dissolve":{}}},
          {"name":"d","draw":{"type":"sprite"}} ]})";
        EffectAsset a;
        String where;
        expect(parse(TEXT, &a, &where) == R::OK, "흐름·녹음 읽기");
        const Array<EffectAsset::Draw>& w = a.draws();
        if (w.size() != 4) { return; }
        expect(w[0].surface.flow == EffectFlow::FLIPBOOK && w[0].surface.flowStrength == 0.25f && w[0].flowTexture == 0 && !w[0].surface.dissolve &&
               w[0].draw.flowPeriodNs == 0, "플립북 칸");
        const EffectSurface2D& m = w[1].surface;
        expect(m.flow == EffectFlow::MAP && m.flowStrength == -0.5f && m.flowScale == 3.0f && w[1].draw.flowPeriodNs == 1500 * MS && w[1].flowTexture == 1, "흐름 지도 칸");
        expect(m.dissolve && m.dissolveScale == 2.0f && m.dissolveSoftness == 0.0f && m.dissolveEdge == 0.125f && m.dissolveEdgeColor.x == 1.0f &&
               m.dissolveEdgeColor.y == 0.5f && m.dissolveEdgeColor.z == 0.25f && m.dissolveEdgeColor.w == 0.75f && w[1].dissolveTexture == 0, "녹음 칸");
        expect(w[2].surface.flow == EffectFlow::FLIPBOOK && w[2].flowTexture == EffectAsset::NONE && w[2].surface.dissolve &&
               w[2].dissolveTexture == EffectAsset::NONE && w[2].surface.dissolveSoftness == 0.1f, "텍스처 없는 흐름·녹음");
        expect(w[3].surface.flow == EffectFlow::NONE && !w[3].surface.dissolve, "기본은 없음");
        Array<AssetId> ids;
        a.dependencies(&ids);
        expect(ids.size() == 3 && ids[0].type == AssetType::SPRITE_SHEET && ids[1].type == AssetType::TEXTURE && ids[1].path.view() == StringView("t/move") &&
               ids[2].type == AssetType::TEXTURE && ids[2].path.view() == StringView("t/swirl"), "의존: 시트 뒤 텍스처");
        alignas(8) static const unsigned char fake[16] = {};   // 주소만 씁니다
        const Texture* t[2] = { reinterpret_cast<const Texture*>(fake), nullptr };
        expect(a.attachTextures(t, 1) == R::TEXTURE && a.attachTextures(t, 2) == R::TEXTURE && !w[0].surface.flowTexture, "텍스처 없음");
        t[1] = reinterpret_cast<const Texture*>(fake + 8);
        expect(a.attachTextures(t, 2) == R::OK && w[0].surface.flowTexture == t[0] && w[1].surface.flowTexture == t[1] && w[1].surface.dissolveTexture == t[0] &&
               !w[2].surface.flowTexture, "텍스처 묶기");

        // 위상: 70 분 가까운 나이에서도 1 µs 가 구별되고 [0, 1) 안.
        expect(EffectBatch2D::flowPhase(0, 1000 * MS) == 0.0f && EffectBatch2D::flowPhase(250000, 1000 * MS) == 0.25f, "위상");
        expect(EffectBatch2D::flowPhase(4000250000u, 1000 * MS) == 0.25f && EffectBatch2D::flowPhase(4000250001u, 1000 * MS) > 0.25f, "오래된 나이의 위상");
        expect(EffectBatch2D::flowPhase(4294967295u, 700 * MS) == float(double(4294967295u % 700000u) / 700000.0), "나이의 끝");
        expect(EffectBatch2D::flowPhase(123, 1) == 0.0f, "1 µs 보다 짧은 되풀이");
    }

    void sheets() {
        const char* const SHEET = R"({"texture":"t","sprites":{"a":{"rect":[0,0,4,4]},"b":{"rect":[4,0,8,4]},"c":{"rect":[0,4,4,8]}}})";
        const char* const TEXT = R"({"emitters":[{"name":"x","draw":{"type":"sprite","sheet":"s","sprite":"b","frames":%u}},{"name":"y","draw":{"type":"sprite"}}]})";
        SpriteSheet loose, bound;
        uint32_t line = 0;
        expect(SpriteSheet::parse(SHEET, std::strlen(SHEET), &loose, &line) == SpriteSheet::Result::OK &&
               SpriteSheet::parse(SHEET, std::strlen(SHEET), &bound, &line) == SpriteSheet::Result::OK, "시트 읽기");
        alignas(8) static const unsigned char fake[8] = {};   // 주소만 씁니다
        expect(bound.attachTexture(reinterpret_cast<const Texture*>(fake), 8, 8) == SpriteSheet::Result::OK, "시트 묶기");
        for (uint32_t frames = 2; frames < 4; ++frames) {
            char text[256];
            std::snprintf(text, sizeof(text), TEXT, frames);
            EffectAsset a;
            expect(parse(text, &a) == R::OK, "시트 쓰는 이펙트");
            const SpriteSheet *none = nullptr, *l = &loose, *s = &bound;
            expect(a.attachSheets(nullptr, 0) == R::SHEET && a.attachSheets(&none, 1) == R::SHEET && a.attachSheets(&l, 1) == R::SHEET, "시트 없음");
            expect(a.attachSheets(&s, 1) == (frames == 2 ? R::OK : R::SPRITE), "컷이 시트 안");
            if (frames == 2) { expect(a.draws()[0].draw.sheet == s && a.draws()[0].draw.firstSprite == 1 && !a.draws()[1].draw.sheet, "묶은 컷"); }
        }
        EffectAsset a;
        const SpriteSheet* s = &bound;
        expect(parse(R"({"emitters":[{"name":"x","draw":{"type":"sprite","sheet":"s","sprite":"z"}}]})", &a) == R::OK && a.attachSheets(&s, 1) == R::SPRITE, "없는 컷");
    }

    /// 잔상(FX1e): 파티클마다 태어날 때의 모습을 끝까지 지님.
    void afterimages() {
        // 이펙트: 거리 10 마다(간격 둘 가운데 0 이 아닌 것 하나), 수명 100 ms.
        const auto make = [](Effect* out, float rate, float perDistance, uint32_t most) {
            EffectBuilder b;
            EffectEmitterDesc d;
            d.maxParticles = most;
            d.loop = true;
            d.rate = rate;
            d.perDistance = perDistance;
            d.life = 0.1f;
            d.size = 1.0f;
            b.emitter(d);
            expect(b.build(out) == EffectBuilder::Result::OK, "잔상 이펙트");
        };
        const auto paired = [](const AfterimageTrack& t, const EffectPlayer& p) {
            bool ok = t.entries().size() == p.particles(0).count();
            for (uint32_t i = 0; ok && i < p.particles(0).count(); ++i) { ok = t.entries()[i].ordinal == p.particles(0).ordinal()[i]; }
            return ok;
        };
        // 시간: 초당 50 = 20 ms 마다. 10 ms 씩 돌며 모습 번호를 프레임으로 줌 → 둘에 한 번 태어나고, 그 프레임의 번호를 지님.
        Effect timed;
        make(&timed, 50, 0, 64);
        EffectPlayer p;
        p.setEffect(&timed);
        p.play(1);
        AfterimageTrack t;
        bool ok = true;
        uint32_t bornAt[64] = {}, born = 0;
        for (uint32_t f = 0; f < 40; ++f) {
            p.update(10 * MS);
            while (born < p.emitted(0)) { bornAt[born++] = f; }
            t.update(p, 0, f);
            ok = ok && paired(t, p);
            for (const AfterimageTrack::Entry& e : t.entries()) { ok = ok && e.look == bornAt[e.ordinal]; }
        }
        expect(ok && born >= 19 && born <= 21, "시간 간격: 태어난 프레임의 모습");
        expect(t.entries().size() == 5, "수명 100 ms 에 20 ms 간격이면 다섯");
        // 그치면 남은 것은 모습을 지닌 채 수명까지. 그 뒤의 모습은 가져가지 않음.
        p.stop();
        size_t last = t.entries().size();
        for (uint32_t f = 0; f < 11; ++f) {
            p.update(10 * MS);
            t.update(p, 0, 999);
            ok = ok && paired(t, p) && t.entries().size() <= last;
            for (const AfterimageTrack::Entry& e : t.entries()) { ok = ok && e.look == bornAt[e.ordinal]; }
            last = t.entries().size();
            if (f == 5) { expect(last > 0, "그친 뒤에도 남음"); }
        }
        expect(ok && last == 0, "그친 뒤 끝까지");
        // 다시 재생: 순번이 0 부터 다시라도 옛 모습을 물려받지 않음.
        p.play(1);
        p.update(50 * MS);
        t.update(p, 0, 7);
        p.play(1);
        p.update(50 * MS);
        t.update(p, 0, 8);
        ok = paired(t, p) && !t.entries().empty();
        for (const AfterimageTrack::Entry& e : t.entries()) { ok = ok && e.look == 7; }
        // 같은 시각까지 똑같이 다시 돈 것은 가릴 수 없어 그대로이고, 더 짧게 돈 것은 새로 받습니다.
        p.play(1);
        p.update(30 * MS);
        t.update(p, 0, 9);
        for (const AfterimageTrack::Entry& e : t.entries()) { ok = ok && e.look == 9; }
        expect(ok, "다시 재생하면 새 모습");
        // 거리: 10 px 마다. 서 있으면 안 찍고, 한 프레임에 여럿이면 모두 그 프레임의 모습.
        Effect moved;
        make(&moved, 0, 0.1f, 64);
        p.setEffect(&moved);
        p.play(1);
        t.clear();
        p.update(10 * MS);
        t.update(p, 0, 0);
        expect(t.entries().empty(), "서 있으면 찍지 않음");
        p.setPosition(vec3(35, 0, 0));
        p.update(10 * MS);
        t.update(p, 0, 1);
        expect(t.entries().size() == 3 && t.entries()[0].look == 1 && t.entries()[2].look == 1, "거리 간격: 35 px 에 셋");
        p.setPosition(vec3(41, 0, 0));
        p.setAngle(0.5f);
        p.update(10 * MS);
        t.update(p, 0, AfterimageTrack::NONE);
        expect(t.entries().size() == 4 && t.entries()[3].look == AfterimageTrack::NONE && t.entries()[3].pose == 0.5f && t.entries()[0].look == 1 &&
               t.entries()[0].pose == 0.0f, "모습 없는 것과 자세");
        // 최대 개수: 자리가 없으면 새 것을 안 찍음(옛 것이 남음).
        Effect few;
        make(&few, 1000, 0, 3);
        p.setEffect(&few);
        p.play(1);
        p.update(10 * MS);
        t.clear();
        t.update(p, 0, 1);
        p.update(10 * MS);
        t.update(p, 0, 2);
        ok = t.entries().size() == 3 && p.dropped(0) > 0;
        for (const AfterimageTrack::Entry& e : t.entries()) { ok = ok && e.look == 1; }
        expect(ok, "최대 개수");

        // JSON.
        EffectAsset a;
        String where;
        expect(parse(R"({"emitters":[{"name":"a","spawn":{"per_distance":0.05},"draw":{"type":"afterimage","silhouette":true,"additive":0.5,"priority":-3,"dissolve":{}}},
          {"name":"b","start":{"size":2},"draw":{"type":"afterimage"}},{"name":"c","draw":{"type":"sprite"}}]})", &a, &where) == R::OK, "잔상 읽기");
        if (a.draws().size() != 3) { return; }
        expect(a.draws()[0].afterimage && a.draws()[0].surface.silhouette && a.draws()[0].surface.dissolve && a.draws()[0].priority == -3 &&
               a.effect().emitters()[0].size.low[0] == 1.0f && a.effect().emitters()[0].size.low[1] == 1.0f, "잔상 칸(크기는 배율이라 기본 1)");
        expect(a.draws()[1].afterimage && !a.draws()[1].surface.silhouette && a.effect().emitters()[1].size.low[1] == 2.0f && !a.draws()[2].afterimage &&
               a.effect().emitters()[2].size.low[0] == 16.0f, "잔상의 기본과 배율");
    }

    /// loopMs 가 0 이면 한 번(이미터 100 ms), 아니면 loopMs 와 더 짧은 것 두 loop 이미터.
    void signalEffect(Effect* out, uint64_t loopMs, const uint64_t* ms, uint32_t n) {
        EffectBuilder b;
        EffectEmitterDesc d;
        d.durationNs = (loopMs ? loopMs : 100) * MS;
        d.loop = loopMs != 0;
        b.emitter(d);
        if (loopMs) {
            d.durationNs = loopMs * MS / 2;
            b.emitter(d);
        }
        for (uint32_t i = 0; i < n; ++i) { b.signal(ms[i] * MS, i); }
        expect(b.build(out) == EffectBuilder::Result::OK, "신호 이펙트");
    }

    void signals() {
        // 넣은 순서와 시각 순이 다르고, 같은 시각·0·끝이 있음.
        const uint64_t TIMES[] = { 70, 0, 100, 70, 33 };
        const uint32_t ORDER[] = { 1, 4, 0, 3, 2 };
        const uint64_t DTS[][4] = { { 1, 1, 1, 1 }, { 16, 17, 0, 16 }, { 70, 30, 100, 0 }, { 333, 1, 250, 100 }, { 1000, 1000, 1000, 1000 } };
        for (uint32_t mode = 0; mode < 2; ++mode) {
            Effect fx;
            signalEffect(&fx, mode ? 100 : 0, TIMES, 5);
            expect(fx.signalPeriod() == (mode ? 100 * MS : 0), "되풀이 길이");
            for (const auto& dts : DTS) {
                EffectPlayer p;
                p.setEffect(&fx);
                p.play(1);
                p.update(0);
                expect(p.signals().size() == 1 && p.signals()[0].id == 1, "시각 0 은 첫 update");
                p.update(0);
                expect(p.signals().empty(), "다시 나지 않음");
                Array<uint32_t> got;
                got.pushBack(1);
                uint64_t now = 0;
                for (uint32_t f = 0; now < 1000; ++f) {
                    const uint64_t dt = dts[f % 4] < 1000 - now ? dts[f % 4] : 1000 - now;
                    p.update(dt * MS);
                    now += dt;
                    for (const EffectSignal& s : p.signals()) { got.pushBack(s.id); }
                }
                // 1000 ms = 열 바퀴: 바퀴마다 다섯, 끝과 같은 순간인 다음 바퀴의 0 까지.
                const uint32_t want = mode ? 51 : 5;
                bool ok = got.size() == want;
                for (uint32_t i = 0; i < got.size() && ok; ++i) { ok = got[i] == ORDER[i % 5]; }
                if (!ok) { std::printf("FAIL 신호 열 mode %u dt %u: %u\n", mode, uint32_t(dts[0]), uint32_t(got.size())); ++failures; }
                expect(p.finished() == !mode && p.lostSignals() == 0, "신호 뒤 끝");
                p.stop();
                p.update(500 * MS);
                expect(p.signals().empty() && p.finished(), "stop 뒤 안 남");
            }
        }
        // 이미터보다 늦은 신호까지 기다림.
        Effect late;
        const uint64_t LATE[] = { 400 };
        signalEffect(&late, 0, LATE, 1);
        EffectPlayer p;
        p.setEffect(&late);
        p.play(1);
        p.update(399 * MS);
        expect(!p.finished() && p.signals().empty(), "늦은 신호를 기다림");
        p.pause();
        p.update(50 * MS);
        expect(p.signals().empty(), "멈춘 동안 안 남");
        p.resume();
        p.setSpeed(EffectPlayer::SPEED_ONE / 2);
        p.update(1 * MS);
        expect(p.signals().empty(), "느린 재생");
        p.update(1 * MS);
        expect(p.signals().size() == 1 && p.finished(), "늦은 신호");
        p.update(1 * MS);
        expect(p.signals().empty(), "끝난 뒤 목록이 빔");
        // 상한.
        Effect fast;
        const uint64_t ZERO[] = { 0, 0 };
        signalEffect(&fast, 2, ZERO, 2);
        p.setSpeed(EffectPlayer::SPEED_ONE);
        p.setEffect(&fast);
        p.play(1);
        p.update(10000 * MS);   // 5001 번 × 2
        expect(p.signals().size() == EffectPlayer::MAX_HITS && p.lostSignals() == 10002 - EffectPlayer::MAX_HITS, "신호 상한");
        // 빌더 거절.
        EffectBuilder b;
        EffectEmitterDesc d;
        d.loop = true;
        b.emitter(d);
        b.signal(1001 * MS, 1);
        Effect out;
        expect(b.result() == EffectBuilder::Result::OK && b.build(&out) == EffectBuilder::Result::SIGNAL, "바퀴 밖의 신호");
        b.emitter(d);
        for (uint32_t i = 0; i <= EffectBuilder::MAX_SIGNALS; ++i) { b.signal(0, i); }
        expect(b.result() == EffectBuilder::Result::SIGNAL && b.build(&out) == EffectBuilder::Result::SIGNAL, "너무 많은 신호");
    }

    /// 정의의 내용을 바꾸면(애셋 다시 읽기) 다음 update 가 같은 시드로 처음부터.
    void replaced() {
        EffectAsset small, big;
        expect(parse(R"({"signals":[{"name":"x","ms":0}],"emitters":[{"name":"a","max":4,"loop":true,"spawn":{"rate":100},"draw":{"type":"sprite"}}]})", &small) == R::OK, "작은 것");
        const char* const BIG = R"({"emitters":[{"name":"a","max":4,"loop":true,"draw":{"type":"sprite"}},{"name":"b","max":500,"loop":true,"spawn":{"rate":300},"draw":{"type":"sprite"}}]})";
        expect(parse(BIG, &big) == R::OK, "큰 것");
        EffectPlayer p, stopped, idle, fresh;
        for (EffectPlayer* x : { &p, &stopped, &idle, &fresh }) { x->setEffect(x == &fresh ? &big.effect() : &small.effect()); }
        p.play(9);
        stopped.play(9);
        fresh.play(9);
        p.setPosition(vec3(50, 60, 0));
        fresh.setPosition(vec3(50, 60, 0));
        p.update(500 * MS);
        stopped.update(20 * MS);
        stopped.stop();
        EffectAsset held;   // 관리자의 맞바꾸기와 같은 세 번 옮기기
        held = std::move(small);
        small = std::move(big);
        big = std::move(held);
        fresh.setEffect(&small.effect());
        fresh.play(9);
        p.update(300 * MS);
        fresh.update(300 * MS);
        stopped.update(16 * MS);
        idle.update(16 * MS);
        expect(p.emitterCount() == 2 && p.particles(1).count() == 90 && p.time() == 300 * MS && p.signals().empty(), "새 정의로 처음부터");
        expect(p.particles(1).count() == fresh.particles(1).count() &&
               !std::memcmp(p.particles(1).column(EffectColumn::POSITION_X), fresh.particles(1).column(EffectColumn::POSITION_X), 90 * 4), "새로 재생한 것과 같음");
        expect(stopped.emitterCount() == 2 && stopped.finished() && stopped.aliveCount() == 0, "그친 것은 끝남");
        expect(!idle.isPlaying() && !idle.finished() && idle.play(1), "재생한 적 없는 것");
        // 되돌리면(실패한 사슬) 원래 번호로 돌아와, 그 사이 update 가 없었던 재생기는 이어 감.
        const uint64_t time = p.time();
        held = std::move(small);
        small = std::move(big);
        big = std::move(held);
        held = std::move(small);
        small = std::move(big);
        big = std::move(held);
        p.update(10 * MS);
        expect(p.time() == time + 10 * MS, "되돌린 뒤 이어 감");
    }
}

int main() {
    flame();
    everyField();
    ribbon();
    beam();
    subEmitters();
    scroll();
    rejections();
    surfaces();
    afterimages();
    sheets();
    signals();
    replaced();
    if (failures) { std::printf("%d failed\n", failures); return 1; }
    std::printf("effect asset: all passed\n");
    return 0;
}

#endif
