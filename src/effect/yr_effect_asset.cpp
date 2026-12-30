// 이펙트 JSON 애셋(spec-68 FX1c). 형식은 yr_effect_asset.h 머리 주석. YERM_EFFECT 를 꺼도 이 파일은 짓습니다(거절만 함).
#include "yr_effect_asset.h"

#include "../core/yr_log.h"

#if defined(YR_EFFECT)
#include "../core/yr_json.h"
#include "../scene/yr_timeline.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#endif

namespace yr {

    const char* EffectAsset::resultName(Result r) {
        switch (r) {
        case Result::OK: return "OK";
        case Result::JSON: return "JSON";
        case Result::UNKNOWN_FIELD: return "UNKNOWN_FIELD";
        case Result::MISSING: return "MISSING";
        case Result::BAD_VALUE: return "BAD_VALUE";
        case Result::UNKNOWN_MODULE: return "UNKNOWN_MODULE";
        case Result::UNKNOWN_DRAW: return "UNKNOWN_DRAW";
        case Result::NAME_COLLISION: return "NAME_COLLISION";
        case Result::BUILD: return "BUILD";
        case Result::SHEET: return "SHEET";
        case Result::SPRITE: return "SPRITE";
        case Result::TEXTURE: return "TEXTURE";
        case Result::NOT_BUILT: return "NOT_BUILT";
        }
        return "?";
    }

    bool AssetLoader<EffectAsset>::read(const Array<uint8_t>& bytes, EffectAsset* out, uint32_t* detail) {
        uint32_t line = 0;
        String where;
        const EffectAsset::Result r = EffectAsset::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), out, &line, &where);
        const uint32_t more = r == EffectAsset::Result::BUILD ? uint32_t(out->builderResult()) : line;
        *detail = uint32_t(r) | (more << 8);
        if (r == EffectAsset::Result::OK) { return true; }
        YR_LOG("[effect] %s(%u) %s\n", EffectAsset::resultName(r), more, where.cStr());
        return false;
    }

    void EffectAsset::dependencies(Array<AssetId>* out) const {
        for (const String& s : sheetPaths_) { out->pushBack(AssetId{ AssetType::SPRITE_SHEET, s.clone() }); }
        for (const String& t : texturePaths_) { out->pushBack(AssetId{ AssetType::TEXTURE, t.clone() }); }
    }

#if !defined(YR_EFFECT)

    EffectAsset::Result EffectAsset::parse(const char*, size_t, EffectAsset* out, uint32_t* line, String* where) {
        *out = EffectAsset();
        if (line) { *line = 0; }
        if (where) { *where = String(); }
        return Result::NOT_BUILT;
    }

    EffectAsset::Result EffectAsset::attachSheets(const SpriteSheet* const*, uint32_t) { return Result::NOT_BUILT; }
    EffectAsset::Result EffectAsset::attachTextures(const Texture* const*, uint32_t) { return Result::NOT_BUILT; }

#else

    namespace {
        using R = EffectAsset::Result;

        constexpr double RADIAN = 3.14159265358979323846 / 180.0;

        /// 읽는 중인 칸의 자리(부르는 쪽 스택에 이어 놓음).
        struct At {
            const At* up = nullptr;
            /// 객체의 칸 이름. nullptr 이면 배열의 index.
            const char* key = nullptr;
            size_t index = 0;
        };

        /// 값 칸의 꼴.
        struct Shape {
            /// 배열일 때의 성분 수.
            uint32_t components;
            /// 수 하나도 되는지(네 칸에 같은 수).
            bool scalar;
            double scale;
        };
        constexpr Shape NUMBER{ 0, true, 1.0 };
        constexpr Shape DEGREES{ 0, true, RADIAN };
        constexpr Shape MILLISECONDS{ 0, true, 0.001 };
        constexpr Shape SIZE{ 2, true, 1.0 };
        constexpr Shape FOUR{ 4, false, 1.0 };

        /// 읽기 한 번. 첫 잘못의 이유와 자리를 기억합니다. 칸 읽기는 칸이 없으면 out 을 그대로 두고 true 입니다(required 면 MISSING).
        class EffectReader {
        public:
            R error = R::OK;
            String where;

            bool fail(R r, const At& at) {
                if (error != R::OK) { return false; }
                error = r;
                where = String();
                write(at);
                return false;
            }
            bool fail(R r, const At& at, const char* key) { return fail(r, At{ &at, key, 0 }); }

            /// 객체이고 이 칸들만 가짐.
            template<size_t N> bool only(const Json& o, const At& at, const char* const (&keys)[N]) {
                if (!o.isObject()) { return fail(R::BAD_VALUE, at); }
                for (size_t i = 0; i < o.size(); ++i) {
                    bool known = false;
                    for (size_t k = 0; k < N && !known; ++k) { known = std::strcmp(o.keyAt(i), keys[k]) == 0; }
                    if (!known) { return fail(R::UNKNOWN_FIELD, at, o.keyAt(i)); }
                }
                return true;
            }

            /// 배열 칸. 없으면 *out = nullptr.
            bool list(const Json& o, const At& at, const char* key, const Json** out) {
                *out = o.find(key);
                return !*out || (*out)->isArray() || fail(R::BAD_VALUE, at, key);
            }

            bool number(const Json& o, const At& at, const char* key, float* out, double scale = 1.0, bool required = false) {
                const Json* v = o.find(key);
                if (!v) { return !required || fail(R::MISSING, at, key); }
                return finite(*v, scale, out) || fail(R::BAD_VALUE, at, key);
            }

            bool integer(const Json& o, const At& at, const char* key, int64_t min, int64_t max, int64_t* out, bool required = false) {
                const Json* v = o.find(key);
                if (!v) { return !required || fail(R::MISSING, at, key); }
                if (!v->isInteger() || v->asDouble() < double(min) || v->asDouble() > double(max)) { return fail(R::BAD_VALUE, at, key); }
                *out = v->asInt64();
                return true;
            }

            bool flag(const Json& o, const At& at, const char* key, bool* out) {
                const Json* v = o.find(key);
                if (!v) { return true; }
                if (!v->isBool()) { return fail(R::BAD_VALUE, at, key); }
                *out = v->asBool();
                return true;
            }

            /// ms → ns(0 ~ 1 시간).
            bool time(const Json& o, const At& at, const char* key, uint64_t* out, bool required = false) {
                const Json* v = o.find(key);
                if (!v) { return !required || fail(R::MISSING, at, key); }
                const double d = v->isNumber() ? v->asDouble() : -1.0;
                if (!(d >= 0.0 && d <= 3600000.0)) { return fail(R::BAD_VALUE, at, key); }
                *out = uint64_t(std::llround(d * 1e6));
                return true;
            }

            /// 점·방향: [x, y], most 가 3 이면 [x, y, z] 도.
            bool vector(const Json& o, const At& at, const char* key, uint32_t most, vec3* out, bool required = false) {
                const Json* v = o.find(key);
                if (!v) { return !required || fail(R::MISSING, at, key); }
                if (!v->isArray() || v->size() < 2 || v->size() > most) { return fail(R::BAD_VALUE, at, key); }
                vec3 r(0, 0, 0);
                for (uint32_t i = 0; i < v->size(); ++i) { if (!finite(v->at(i), 1.0, &r[i])) { return fail(R::BAD_VALUE, at, key); } }
                *out = r;
                return true;
            }
            /// 같은 것을 배열의 원소로.
            bool vector(const Json& v, const At& at, uint32_t most, vec3* out) {
                if (!v.isArray() || v.size() < 2 || v.size() > most) { return fail(R::BAD_VALUE, at); }
                vec3 r(0, 0, 0);
                for (uint32_t i = 0; i < v.size(); ++i) { if (!finite(v.at(i), 1.0, &r[i])) { return fail(R::BAD_VALUE, at); } }
                *out = r;
                return true;
            }

            /// 정해진 이름 가운데 하나 → 번호.
            template<size_t N> bool choice(const Json& o, const At& at, const char* key, const char* const (&names)[N], uint32_t* out,
                                           bool required = false, R unknown = R::BAD_VALUE) {
                const Json* v = o.find(key);
                if (!v) { return !required || fail(R::MISSING, at, key); }
                if (!v->isString()) { return fail(R::BAD_VALUE, at, key); }
                for (uint32_t i = 0; i < N; ++i) {
                    if (std::strcmp(v->asString(), names[i]) == 0) {
                        *out = i;
                        return true;
                    }
                }
                return fail(unknown, at, key);
            }

            bool text(const Json& o, const At& at, const char* key, StringView* out, bool required = false) {
                const Json* v = o.find(key);
                if (!v) { return !required || fail(R::MISSING, at, key); }
                size_t n = 0;
                const char* p = v->isString() ? v->asString(&n) : nullptr;
                if (n == 0) { return fail(R::BAD_VALUE, at, key); }
                *out = StringView(p, n);
                return true;
            }

            /// 색 상수 [r, g, b, a].
            bool color(const Json& o, const At& at, const char* key, vec4* out) {
                const Json* v = o.find(key);
                return !v || item(*v, FOUR, out) || fail(R::BAD_VALUE, at, key);
            }

            /// 상수 곡선 [[t, 값], …].
            bool keys(const Json& o, const At& at, const char* key, const Shape& shape, Array<EffectKey>* out) {
                const Json* v = o.find(key);
                return !v || curve(*v, At{ &at, key, 0 }, shape, out);
            }

            /// "name" → id. names 는 지금까지의 이름, repeat 면 같은 이름을 다시 써도 됨.
            bool name(const Json& o, const At& at, Array<StringView>* names, bool repeat, uint32_t* id) {
                StringView s;
                if (!text(o, at, "name", &s, true)) { return false; }
                *id = timelineId(s.data(), s.size());
                for (const StringView& n : *names) {
                    if (timelineId(n.data(), n.size()) == *id && !(repeat && n == s)) { return fail(R::NAME_COLLISION, at, "name"); }
                }
                names->pushBack(s);
                return true;
            }

            /// 값 칸(머리 주석 "값").
            bool value(const Json& o, const At& at, const char* key, const Shape& shape, EffectValue* out, bool required = false) {
                const Json* v = o.find(key);
                if (!v) { return !required || fail(R::MISSING, at, key); }
                const At here{ &at, key, 0 };
                vec4 a, b;
                if (!v->isObject()) {
                    if (!item(*v, shape, &a)) { return fail(R::BAD_VALUE, here); }
                    *out = EffectValue(a);
                    return true;
                }
                static const char* const KINDS[] = { "range", "curve", "curves" };
                if (!only(*v, here, KINDS)) { return false; }
                if (v->size() != 1) { return fail(R::BAD_VALUE, here); }
                const Json& body = v->at(0);
                const At inner{ &here, v->keyAt(0), 0 };
                if (!body.isArray()) { return fail(R::BAD_VALUE, inner); }
                if (std::strcmp(v->keyAt(0), "range") == 0) {
                    if (body.size() != 2 || !item(body.at(0), shape, &a) || !item(body.at(1), shape, &b)) { return fail(R::BAD_VALUE, inner); }
                    *out = EffectValue::range(a, b);
                    return true;
                }
                Array<EffectKey> first, second;
                if (std::strcmp(v->keyAt(0), "curve") == 0) {
                    if (!curve(body, inner, shape, &first)) { return false; }
                    *out = EffectValue::curve(first.data(), uint32_t(first.size()));
                    return true;
                }
                if (body.size() != 2) { return fail(R::BAD_VALUE, inner); }
                if (!curve(body.at(0), At{ &inner, nullptr, 0 }, shape, &first) || !curve(body.at(1), At{ &inner, nullptr, 1 }, shape, &second)) { return false; }
                *out = EffectValue::curves(first.data(), uint32_t(first.size()), second.data(), uint32_t(second.size()));
                return true;
            }

        private:
            static bool finite(const Json& v, double scale, float* out) {
                if (!v.isNumber()) { return false; }
                const float f = float(v.asDouble() * scale);
                if (!std::isfinite(f)) { return false; }
                *out = f;
                return true;
            }
            static bool item(const Json& v, const Shape& shape, vec4* out) {
                if (v.isNumber()) {
                    float f = 0.0f;
                    if (!shape.scalar || !finite(v, shape.scale, &f)) { return false; }
                    *out = vec4(f);
                    return true;
                }
                if (!v.isArray() || shape.components == 0 || v.size() != shape.components) { return false; }
                vec4 r(0, 0, 0, 0);
                for (uint32_t i = 0; i < shape.components; ++i) { if (!finite(v.at(i), shape.scale, &r[i])) { return false; } }
                *out = r;
                return true;
            }
            bool curve(const Json& v, const At& at, const Shape& shape, Array<EffectKey>* out) {
                if (!v.isArray() || v.size() == 0) { return fail(R::BAD_VALUE, at); }
                for (size_t i = 0; i < v.size(); ++i) {
                    const Json& k = v.at(i);
                    EffectKey key;
                    vec4 a;
                    if (!k.isArray() || k.size() != 2 || !finite(k.at(0), 1.0, &key.t) || !item(k.at(1), shape, &a) || key.t < 0.0f || key.t > 1.0f ||
                        (i > 0 && !(key.t > out->back().t))) { return fail(R::BAD_VALUE, At{ &at, nullptr, i }); }
                    out->pushBack(EffectKey(key.t, a));
                }
                return true;
            }
            void write(const At& at) {
                if (at.up) { write(*at.up); }
                if (at.key) {
                    if (!where.empty()) { where += '.'; }
                    where += at.key;
                }
                else if (at.up) {
                    char number[24];
                    std::snprintf(number, sizeof(number), "[%u]", unsigned(at.index));
                    where += number;
                }
            }
        };

        /// 모듈 하나를 읽어 빌더에.
        bool readModule(EffectReader& r, const Json& o, const At& at, EffectBuilder& b, uint32_t e) {
            if (!o.isObject()) { return r.fail(R::BAD_VALUE, at); }
            enum Kind : uint32_t { GRAVITY, DRAG, SPEED_LIMIT, ATTRACT, VORTEX, NOISE_WIND, COLLIDE_PLANE, COLLIDE_CIRCLE, COLLIDE_BOX,
                                   SIZE_OVER_LIFE, COLOR_OVER_LIFE, ROTATION_OVER_LIFE, FRAME_OVER_LIFE, DISSOLVE_OVER_LIFE };
            static const char* const TYPES[] = { "gravity", "drag", "speed_limit", "attract", "vortex", "noise_wind", "collide_plane", "collide_circle",
                                                 "collide_box", "size_over_life", "color_over_life", "rotation_over_life", "frame_over_life", "dissolve_over_life" };
            static const char* const FRAMES[] = { "emitter", "world" };
            uint32_t type = 0;
            if (!r.choice(o, at, "type", TYPES, &type, true, R::UNKNOWN_MODULE)) { return false; }
            uint32_t frame = type == GRAVITY ? 1u : 0u;
            vec3 p(0, 0, 0), q(0, 0, 0);
            float x = 0.0f, radius = 0.0f, angle = 0.0f;
            EffectValue v;

            if (type == GRAVITY) {
                static const char* const KEYS[] = { "type", "force", "frame" };
                if (!r.only(o, at, KEYS) || !r.vector(o, at, "force", 2, &p, true) || !r.choice(o, at, "frame", FRAMES, &frame)) { return false; }
                b.force(e, p, EffectFrame(frame));
            }
            else if (type == DRAG) {
                static const char* const KEYS[] = { "type", "amount" };
                if (!r.only(o, at, KEYS) || !r.number(o, at, "amount", &x, 1.0, true)) { return false; }
                b.drag(e, x);
            }
            else if (type == SPEED_LIMIT) {
                static const char* const KEYS[] = { "type", "speed" };
                if (!r.only(o, at, KEYS) || !r.number(o, at, "speed", &x, 1.0, true)) { return false; }
                b.speedLimit(e, x);
            }
            else if (type == ATTRACT) {
                static const char* const KEYS[] = { "type", "point", "strength", "radius", "frame" };
                if (!r.only(o, at, KEYS) || !r.vector(o, at, "point", 2, &p) || !r.number(o, at, "strength", &x, 1.0, true) ||
                    !r.number(o, at, "radius", &radius) || !r.choice(o, at, "frame", FRAMES, &frame)) { return false; }
                b.attract(e, p, x, radius, EffectFrame(frame));
            }
            else if (type == VORTEX) {
                static const char* const KEYS[] = { "type", "center", "strength", "radius", "frame" };
                if (!r.only(o, at, KEYS) || !r.vector(o, at, "center", 2, &p) || !r.number(o, at, "strength", &x, 1.0, true) ||
                    !r.number(o, at, "radius", &radius) || !r.choice(o, at, "frame", FRAMES, &frame)) { return false; }
                b.vortex(e, p, x, radius, vec3(0, 0, 1), EffectFrame(frame));
            }
            else if (type == NOISE_WIND) {
                static const char* const KEYS[] = { "type", "strength", "scale", "speed" };
                float speed = 1.0f;
                const Json* s = o.find("strength");
                if (!r.only(o, at, KEYS)) { return false; }
                if (s && s->isNumber()) {
                    if (!r.number(o, at, "strength", &x)) { return false; }
                    p = vec3(x, x, 0);
                }
                else if (!r.vector(o, at, "strength", 2, &p, true)) { return false; }
                if (!r.number(o, at, "scale", &radius, 1.0, true) || !r.number(o, at, "speed", &speed)) { return false; }
                b.noiseWind(e, p, radius, speed);
            }
            else if (type == COLLIDE_PLANE || type == COLLIDE_CIRCLE || type == COLLIDE_BOX) {
                EffectBounce bounce;
                if (!o.isObject() || !r.number(o, at, "bounce", &bounce.bounce) || !r.number(o, at, "friction", &bounce.friction) ||
                    !r.number(o, at, "particle_radius", &bounce.radius) || !r.flag(o, at, "kill", &bounce.kill) || !r.choice(o, at, "frame", FRAMES, &frame)) { return false; }
                bounce.frame = EffectFrame(frame);
                if (type == COLLIDE_PLANE) {
                    static const char* const KEYS[] = { "type", "point", "normal", "bounce", "friction", "particle_radius", "kill", "frame" };
                    if (!r.only(o, at, KEYS) || !r.vector(o, at, "point", 2, &p) || !r.vector(o, at, "normal", 2, &q, true)) { return false; }
                    b.collidePlane(e, p, q, bounce);
                }
                else if (type == COLLIDE_CIRCLE) {
                    static const char* const KEYS[] = { "type", "center", "radius", "inside", "bounce", "friction", "particle_radius", "kill", "frame" };
                    bool inside = false;
                    if (!r.only(o, at, KEYS) || !r.vector(o, at, "center", 2, &p) || !r.number(o, at, "radius", &radius, 1.0, true) ||
                        !r.flag(o, at, "inside", &inside)) { return false; }
                    b.collideCircle(e, p, radius, inside, bounce);
                }
                else {
                    static const char* const KEYS[] = { "type", "center", "half", "angle_deg", "bounce", "friction", "particle_radius", "kill", "frame" };
                    if (!r.only(o, at, KEYS) || !r.vector(o, at, "center", 2, &p) || !r.vector(o, at, "half", 2, &q, true) ||
                        !r.number(o, at, "angle_deg", &angle, RADIAN)) { return false; }
                    b.collideBox(e, p, q, angle, bounce);
                }
            }
            else if (type == SIZE_OVER_LIFE) {
                static const char* const KEYS[] = { "type", "scale" };
                if (!r.only(o, at, KEYS) || !r.value(o, at, "scale", SIZE, &v, true)) { return false; }
                b.sizeOverLife(e, v);
            }
            else if (type == COLOR_OVER_LIFE) {
                static const char* const KEYS[] = { "type", "color" };
                if (!r.only(o, at, KEYS) || !r.value(o, at, "color", FOUR, &v, true)) { return false; }
                b.colorOverLife(e, v);
            }
            else if (type == ROTATION_OVER_LIFE) {
                static const char* const KEYS[] = { "type", "speed_deg" };
                if (!r.only(o, at, KEYS) || !r.value(o, at, "speed_deg", DEGREES, &v, true)) { return false; }
                b.rotationOverLife(e, v);
            }
            else if (type == FRAME_OVER_LIFE) {
                static const char* const KEYS[] = { "type", "frame" };
                if (!r.only(o, at, KEYS) || !r.value(o, at, "frame", NUMBER, &v, true)) { return false; }
                b.frameOverLife(e, v);
            }
            else if (type == DISSOLVE_OVER_LIFE) {
                static const char* const KEYS[] = { "type", "amount" };
                if (!r.only(o, at, KEYS) || !r.value(o, at, "amount", NUMBER, &v, true)) { return false; }
                b.dissolveOverLife(e, v);
            }
            else { return r.fail(R::UNKNOWN_MODULE, at, "type"); }
            return b.result() == EffectBuilder::Result::OK || r.fail(R::BUILD, at);
        }

        bool readShape(EffectReader& r, const Json& o, const At& at, EffectEmitterDesc* d) {
            static const char* const TYPES[] = { "point", "circle", "box", "line", "cone" };
            if (!o.isObject()) { return r.fail(R::BAD_VALUE, at); }
            uint32_t type = 0;
            if (!r.choice(o, at, "type", TYPES, &type, true) || !r.vector(o, at, "center", 3, &d->center)) { return false; }
            d->shape = EffectShape(type);
            if (d->shape == EffectShape::POINT) {
                static const char* const KEYS[] = { "type", "center" };
                return r.only(o, at, KEYS);
            }
            else if (d->shape == EffectShape::CIRCLE) {
                static const char* const KEYS[] = { "type", "center", "radius", "inner_radius", "outward" };
                return r.only(o, at, KEYS) && r.number(o, at, "radius", &d->radius, 1.0, true) && r.number(o, at, "inner_radius", &d->innerRadius) &&
                       r.flag(o, at, "outward", &d->outward);
            }
            else if (d->shape == EffectShape::BOX) {
                static const char* const KEYS[] = { "type", "center", "half" };
                return r.only(o, at, KEYS) && r.vector(o, at, "half", 3, &d->half, true);
            }
            else if (d->shape == EffectShape::LINE) {
                static const char* const KEYS[] = { "type", "center", "end" };
                return r.only(o, at, KEYS) && r.vector(o, at, "end", 3, &d->end, true);
            }
            else if (d->shape == EffectShape::CONE) {
                static const char* const KEYS[] = { "type", "center", "radius", "inner_radius", "angle_deg", "spread_deg" };
                return r.only(o, at, KEYS) && r.number(o, at, "radius", &d->radius) && r.number(o, at, "inner_radius", &d->innerRadius) &&
                       r.number(o, at, "angle_deg", &d->angle, RADIAN) && r.number(o, at, "spread_deg", &d->spread, RADIAN);
            }
            return r.fail(R::BAD_VALUE, at, "type");
        }

        /// textures: [0] 흐름, [1] 녹음, [2]·[3] 무늬.
        bool readDraw(EffectReader& r, const Json& o, const At& at, EffectEmitterDesc* d, EffectAsset::Draw* out, StringView* sheet, StringView* textures) {
            static const char* const TYPES[] = { "sprite", "afterimage", "ribbon", "beam" };
            static const char* const SORTS[] = { "none", "birth", "back_to_front" };
            static const char* const KEYS[] = { "type", "sheet", "sprite", "frames", "additive", "sort", "stretch", "pivot", "priority", "flow", "scroll", "dissolve" };
            static const char* const AFTERIMAGE[] = { "type", "silhouette", "additive", "priority", "dissolve" };
            static const char* const RIBBON[] = { "type", "sheet", "sprite", "additive", "priority", "scroll", "dissolve", "trail", "smooth", "tile_px", "edge" };
            static const char* const BEAM[] = { "type", "sheet", "sprite", "additive", "priority", "scroll", "dissolve", "smooth", "tile_px", "end", "points", "jitter", "jitter_ms", "width_jitter" };
            if (!o.isObject()) { return r.fail(R::BAD_VALUE, at); }
            uint32_t type = 0, sort = 0;
            int64_t frames = 1, priority = 0;
            vec3 pivot(0.5f, 0.5f, 0);
            StringView sprite;
            if (!r.choice(o, at, "type", TYPES, &type, true, R::UNKNOWN_DRAW) || !(type == 1 ? r.only(o, at, AFTERIMAGE) : type == 2 ? r.only(o, at, RIBBON) : type == 3 ? r.only(o, at, BEAM) : r.only(o, at, KEYS)) || !r.text(o, at, "sheet", sheet) ||
                !r.text(o, at, "sprite", &sprite, sheet->size() != 0) || !r.integer(o, at, "frames", 1, 65536, &frames) ||
                !r.value(o, at, "additive", NUMBER, &d->additive) || !r.choice(o, at, "sort", SORTS, &sort) ||
                !r.number(o, at, "stretch", &out->draw.stretch) || !r.vector(o, at, "pivot", 2, &pivot) ||
                !r.integer(o, at, "priority", -32768, 32767, &priority)) { return false; }
            if (out->draw.stretch < 0.0f) { return r.fail(R::BAD_VALUE, at, "stretch"); }
            if (sheet->size() == 0 && (sprite.size() || frames != 1)) { return r.fail(R::MISSING, at, "sheet"); }
            EffectSurface2D& s = out->surface;
            out->afterimage = type == 1;
            if (out->afterimage && !r.flag(o, at, "silhouette", &s.silhouette)) { return false; }
            if (type >= 2) {
                int64_t smooth = type == 3 ? 1 : out->strip.smooth;
                const Json* edge = nullptr;
                out->ribbon = s.strip = true;
                d->strip = type == 2;
                if (!r.flag(o, at, "trail", &out->strip.trail) || !r.integer(o, at, "smooth", 1, EffectStripDraw2D::MAX_SMOOTH, &smooth) ||
                    !r.number(o, at, "tile_px", &out->strip.tile) || !r.list(o, at, "edge", &edge)) { return false; }
                if (out->strip.tile < 0.0f) { return r.fail(R::BAD_VALUE, at, "tile_px"); }
                out->strip.smooth = uint32_t(smooth);
                if (type == 3) {
                    int64_t points = out->strip.points;
                    out->strip.beam = true;
                    if (!r.vector(o, at, "end", 2, &out->strip.end, true) || !r.integer(o, at, "points", 2, EffectStripDraw2D::MAX_POINTS, &points) ||
                        !r.number(o, at, "jitter", &out->strip.jitter) || !r.time(o, at, "jitter_ms", &out->strip.jitterNs) || !r.number(o, at, "width_jitter", &out->strip.widthJitter)) { return false; }
                    if (out->strip.jitter < 0.0f) { return r.fail(R::BAD_VALUE, at, "jitter"); }
                    if (out->strip.widthJitter < 0.0f || out->strip.widthJitter > 1.0f) { return r.fail(R::BAD_VALUE, at, "width_jitter"); }
                    out->strip.points = uint32_t(points);
                }
                if (edge) {
                    const At f{ &at, "edge", 0 };
                    if (edge->size() != 2) { return r.fail(R::BAD_VALUE, f); }
                    d->edged = true;
                    if (!r.vector(edge->at(0), At{ &f, nullptr, 0 }, 2, &d->edgeA) || !r.vector(edge->at(1), At{ &f, nullptr, 1 }, 2, &d->edgeB)) { return false; }
                }
            }
            if (const Json* flow = o.find("flow")) {
                static const char* const FLOWS[] = { "flipbook", "map" };
                const At f{ &at, "flow", 0 };
                uint32_t kind = 0;
                if (!flow->isObject()) { return r.fail(R::BAD_VALUE, f); }
                if (!r.choice(*flow, f, "type", FLOWS, &kind, true) || !r.text(*flow, f, "texture", &textures[0])) { return false; }
                if (kind == 0) {
                    static const char* const FLIPBOOK[] = { "type", "texture", "strength" };
                    s.flow = EffectFlow::FLIPBOOK;
                    if (!r.only(*flow, f, FLIPBOOK) || !r.number(*flow, f, "strength", &s.flowStrength, 1.0, textures[0].size() != 0)) { return false; }
                    if (frames < 2) { return r.fail(R::MISSING, at, "frames"); }
                }
                else {
                    static const char* const MAP[] = { "type", "texture", "strength", "period_ms", "scale" };
                    s.flow = EffectFlow::MAP;
                    if (!r.only(*flow, f, MAP) || !r.number(*flow, f, "strength", &s.flowStrength, 1.0, true) ||
                        !r.time(*flow, f, "period_ms", &out->draw.flowPeriodNs, true) || !r.number(*flow, f, "scale", &s.flowScale)) { return false; }
                    if (out->draw.flowPeriodNs == 0) { return r.fail(R::BAD_VALUE, f, "period_ms"); }
                }
            }
            if (const Json* scroll = o.find("scroll")) {
                static const char* const SCROLL[] = { "patterns", "distort", "gradient" };
                static const char* const PATTERN[] = { "texture", "tile_px", "speed" };
                const At f{ &at, "scroll", 0 }, patternsAt{ &f, "patterns", 0 };
                EffectScroll2D& c = s.scroll;
                const Json* patterns = nullptr;
                Array<EffectKey> gradient;
                if (s.flow != EffectFlow::NONE) { return r.fail(R::BAD_VALUE, f); }
                if (!r.only(*scroll, f, SCROLL) || !r.list(*scroll, f, "patterns", &patterns) || !r.number(*scroll, f, "distort", &c.distort) ||
                    !r.keys(*scroll, f, "gradient", FOUR, &gradient)) { return false; }
                if (!patterns) { return r.fail(R::MISSING, patternsAt); }
                if (patterns->size() < 1 || patterns->size() > EffectScroll2D::MAX_PATTERNS) { return r.fail(R::BAD_VALUE, patternsAt); }
                c.patternCount = uint32_t(patterns->size());
                for (uint32_t i = 0; i < c.patternCount; ++i) {
                    const Json& p = patterns->at(i);
                    const At pa{ &patternsAt, nullptr, i };
                    vec3 tile(0, 0, 0), speed(0, 0, 0);
                    if (!r.only(p, pa, PATTERN) || !r.text(p, pa, "texture", &textures[2 + i]) || !r.vector(p, pa, "tile_px", 2, &tile, true) ||
                        !r.vector(p, pa, "speed", 2, &speed)) { return false; }
                    if (!(tile.x > 0.0f && tile.y > 0.0f)) { return r.fail(R::BAD_VALUE, pa, "tile_px"); }
                    c.patterns[i].tile = vec2(tile.x, tile.y);
                    c.patterns[i].speed = vec2(speed.x, speed.y);
                }
                if (scroll->find("gradient") && (gradient.size() < 2 || gradient.size() > EffectScroll2D::MAX_COLORS)) { return r.fail(R::BAD_VALUE, f, "gradient"); }
                c.colorCount = uint32_t(gradient.size());
                for (uint32_t i = 0; i < c.colorCount; ++i) {
                    c.stops[i] = gradient[i].t;
                    c.colors[i] = vec4(gradient[i].value[0], gradient[i].value[1], gradient[i].value[2], gradient[i].value[3]);
                }
                out->draw.scroll = true;
                out->draw.scrollRate = out->strip.scrollRate = c.rate();
            }
            if (const Json* dissolve = o.find("dissolve")) {
                static const char* const DISSOLVE[] = { "texture", "scale", "softness", "edge", "edge_color" };
                const At f{ &at, "dissolve", 0 };
                s.dissolve = true;
                if (!r.only(*dissolve, f, DISSOLVE) || !r.text(*dissolve, f, "texture", &textures[1]) || !r.number(*dissolve, f, "scale", &s.dissolveScale) ||
                    !r.number(*dissolve, f, "softness", &s.dissolveSoftness) || !r.number(*dissolve, f, "edge", &s.dissolveEdge) ||
                    !r.color(*dissolve, f, "edge_color", &s.dissolveEdgeColor)) { return false; }
                if (s.dissolveSoftness < 0.0f) { return r.fail(R::BAD_VALUE, f, "softness"); }
                if (s.dissolveEdge < 0.0f) { return r.fail(R::BAD_VALUE, f, "edge"); }
            }
            out->draw.sort = EffectSort(sort);
            out->draw.spriteCount = uint32_t(frames);
            out->draw.pivot = vec2(pivot.x, pivot.y);
            out->priority = int32_t(priority);
            out->sprite = String(sprite);
            return true;
        }
    }

    EffectAsset::Result EffectAsset::parse(const char* source, size_t size, EffectAsset* out, uint32_t* line, String* where) {
        *out = EffectAsset();
        if (line) { *line = 0; }
        if (where) { *where = String(); }
        size_t errorAt = 0;
        const Json doc = Json::parse(source, size, true, &errorAt);
        if (doc.isDiscarded()) {
            if (line) {
                uint32_t l = 1;
                for (size_t i = 0; i < errorAt && i < size; ++i) { if (source[i] == '\n') { ++l; } }
                *line = l;
            }
            return Result::JSON;
        }

        EffectReader r;
        EffectAsset a;
        EffectBuilder b;
        const auto read = [&]() -> bool {
            static const char* const TOP[] = { "offscreen", "signals", "emitters" };
            static const char* const OFFSCREEN[] = { "continue", "pause" };
            static const char* const SIGNAL[] = { "name", "ms" };
            static const char* const EMITTER[] = { "name", "max", "space", "duration_ms", "loop", "prewarm_ms", "spawn", "start", "modules", "draw", "sub_emitters" };
            static const char* const SPACES[] = { "world", "local" };
            static const char* const SPAWN[] = { "rate", "per_distance", "shape", "bursts" };
            static const char* const BURST[] = { "ms", "count" };
            static const char* const START[] = { "life_ms", "direction_deg", "speed", "size", "rotation_deg", "spin_deg", "color", "user" };
            const At root;
            uint32_t offscreen = 0;
            const Json* emitters = nullptr;
            if (!r.only(doc, root, TOP) || !r.choice(doc, root, "offscreen", OFFSCREEN, &offscreen) || !r.list(doc, root, "emitters", &emitters)) { return false; }
            a.pausesOffscreen_ = offscreen == 1;
            if (!emitters || emitters->size() == 0) { return r.fail(R::MISSING, root, "emitters"); }

            const At emittersAt{ &root, "emitters", 0 };
            Array<StringView> names;
            for (size_t i = 0; i < emitters->size(); ++i) {
                const Json& o = emitters->at(i);
                const At at{ &emittersAt, nullptr, i };
                EffectEmitterDesc d;
                uint32_t space = 0;
                int64_t most = d.maxParticles;
                if (!r.only(o, at, EMITTER) || !r.name(o, at, &names, false, &d.id) || !r.integer(o, at, "max", 1, EffectBuilder::MAX_PARTICLES, &most) ||
                    !r.choice(o, at, "space", SPACES, &space) || !r.time(o, at, "duration_ms", &d.durationNs) || !r.flag(o, at, "loop", &d.loop) ||
                    !r.time(o, at, "prewarm_ms", &d.prewarmNs)) { return false; }
                d.maxParticles = uint32_t(most);
                d.space = EffectSpace(space);

                const Json* bursts = nullptr;
                const At spawnAt{ &at, "spawn", 0 };
                if (const Json* spawn = o.find("spawn")) {
                    if (!r.only(*spawn, spawnAt, SPAWN) || !r.number(*spawn, spawnAt, "rate", &d.rate) || !r.number(*spawn, spawnAt, "per_distance", &d.perDistance) ||
                        !r.list(*spawn, spawnAt, "bursts", &bursts)) { return false; }
                    if (const Json* shape = spawn->find("shape")) { if (!readShape(r, *shape, At{ &spawnAt, "shape", 0 }, &d)) { return false; } }
                }
                const Json* draw = o.find("draw");
                if (const Json* type = draw && draw->isObject() ? draw->find("type") : nullptr) {   // 잔상의 크기는 배율
                    if (type->isString() && !std::strcmp(type->asString(), "afterimage")) {
                        if (d.space != EffectSpace::WORLD) { return r.fail(R::BAD_VALUE, at, "space"); }
                        d.size = 1.0f;
                    }
                    if (type->isString() && !std::strcmp(type->asString(), "ribbon") && draw->find("edge")) { d.size = 1.0f; }   // 칼자국도
                }
                if (const Json* start = o.find("start")) {
                    const At s{ &at, "start", 0 };
                    if (!r.only(*start, s, START) || !r.value(*start, s, "life_ms", MILLISECONDS, &d.life) || !r.value(*start, s, "direction_deg", DEGREES, &d.direction) ||
                        !r.value(*start, s, "speed", NUMBER, &d.speed) || !r.value(*start, s, "size", SIZE, &d.size) ||
                        !r.value(*start, s, "rotation_deg", DEGREES, &d.rotation) || !r.value(*start, s, "spin_deg", DEGREES, &d.spin) ||
                        !r.value(*start, s, "color", FOUR, &d.color) || !r.value(*start, s, "user", FOUR, &d.user)) { return false; }
                }
                if (!draw) { return r.fail(R::MISSING, at, "draw"); }
                Draw one;
                StringView sheet, textures[4];
                if (!readDraw(r, *draw, At{ &at, "draw", 0 }, &d, &one, &sheet, textures)) { return false; }
                if (sheet.size()) {
                    for (uint32_t s = 0; s < a.sheetPaths_.size() && one.sheet == NONE; ++s) { if (a.sheetPaths_[s].view() == sheet) { one.sheet = s; } }
                    if (one.sheet == NONE) {
                        one.sheet = uint32_t(a.sheetPaths_.size());
                        a.sheetPaths_.pushBack(String(sheet));
                    }
                }
                uint32_t* const indices[4] = { &one.flowTexture, &one.dissolveTexture, &one.patternTextures[0], &one.patternTextures[1] };
                for (uint32_t k = 0; k < 4; ++k) {
                    uint32_t& index = *indices[k];
                    if (!textures[k].size()) { continue; }
                    for (uint32_t t = 0; t < a.texturePaths_.size() && index == NONE; ++t) { if (a.texturePaths_[t].view() == textures[k]) { index = t; } }
                    if (index == NONE) {
                        index = uint32_t(a.texturePaths_.size());
                        a.texturePaths_.pushBack(String(textures[k]));
                    }
                }
                a.draws_.pushBack(std::move(one));

                const uint32_t e = b.emitter(d);
                if (b.result() != EffectBuilder::Result::OK) { return r.fail(R::BUILD, at); }
                const At burstsAt{ &spawnAt, "bursts", 0 };
                for (size_t k = 0; bursts && k < bursts->size(); ++k) {
                    const At burstAt{ &burstsAt, nullptr, k };
                    uint64_t ns = 0;
                    int64_t count = 0;
                    if (!r.only(bursts->at(k), burstAt, BURST) || !r.time(bursts->at(k), burstAt, "ms", &ns, true) ||
                        !r.integer(bursts->at(k), burstAt, "count", 1, EffectBuilder::MAX_PARTICLES, &count, true)) { return false; }
                    b.burst(e, ns, uint32_t(count));
                    if (b.result() != EffectBuilder::Result::OK) { return r.fail(R::BUILD, burstAt); }
                }
                const Json* modules = nullptr;
                const At modulesAt{ &at, "modules", 0 };
                if (!r.list(o, at, "modules", &modules)) { return false; }
                for (size_t k = 0; modules && k < modules->size(); ++k) { if (!readModule(r, modules->at(k), At{ &modulesAt, nullptr, k }, b, e)) { return false; } }
            }

            for (size_t i = 0; i < emitters->size(); ++i) {   // 이름을 모두 안 뒤
                static const char* const EVENTS[] = { "birth", "death", "collide", "distance" };
                static const char* const COUNTED[] = { "on", "emitter", "count", "inherit_velocity", "inherit_color" };
                static const char* const COLLIDE[] = { "on", "emitter", "count", "inherit_velocity", "inherit_color", "min_speed" };
                static const char* const DISTANCE[] = { "on", "emitter", "per_distance", "inherit_velocity", "inherit_color" };
                const At at{ &emittersAt, nullptr, i };
                const At subsAt{ &at, "sub_emitters", 0 };
                const Json* subs = nullptr;
                if (!r.list(emitters->at(i), at, "sub_emitters", &subs)) { return false; }
                for (size_t k = 0; subs && k < subs->size(); ++k) {
                    const Json& o = subs->at(k);
                    const At subAt{ &subsAt, nullptr, k };
                    if (!o.isObject()) { return r.fail(R::BAD_VALUE, subAt); }
                    EffectSubEmitter rule;
                    uint32_t on = 0;
                    int64_t count = 1;
                    StringView child;
                    if (!r.choice(o, subAt, "on", EVENTS, &on, true) || !(on == 3 ? r.only(o, subAt, DISTANCE) : on == 2 ? r.only(o, subAt, COLLIDE) : r.only(o, subAt, COUNTED)) ||
                        !r.text(o, subAt, "emitter", &child, true) || !r.integer(o, subAt, "count", 1, EffectBuilder::MAX_PARTICLES, &count, on != 3) ||
                        !r.number(o, subAt, "per_distance", &rule.perDistance, 1.0, on == 3) || !r.number(o, subAt, "inherit_velocity", &rule.inheritVelocity) ||
                        !r.number(o, subAt, "inherit_color", &rule.inheritColor) || !r.number(o, subAt, "min_speed", &rule.minSpeed)) { return false; }
                    size_t to = 0;
                    while (to < names.size() && !(names[to] == child)) { ++to; }
                    if (to <= i || to == names.size()) { return r.fail(R::BAD_VALUE, subAt, "emitter"); }
                    rule.on = EffectSubEvent(on);
                    rule.emitter = uint32_t(to);
                    rule.count = uint32_t(count);
                    b.subEmitter(uint32_t(i), rule);
                    if (b.result() != EffectBuilder::Result::OK) { return r.fail(R::BUILD, subAt); }
                }
            }

            const Json* signals = nullptr;
            const At signalsAt{ &root, "signals", 0 };
            if (!r.list(doc, root, "signals", &signals)) { return false; }
            names.clear();
            for (size_t i = 0; signals && i < signals->size(); ++i) {
                const At at{ &signalsAt, nullptr, i };
                uint32_t id = 0;
                uint64_t ns = 0;
                if (!r.only(signals->at(i), at, SIGNAL) || !r.name(signals->at(i), at, &names, true, &id) || !r.time(signals->at(i), at, "ms", &ns, true)) { return false; }
                b.signal(ns, id);
                if (b.result() != EffectBuilder::Result::OK) { return r.fail(R::BUILD, at); }
            }
            const EffectBuilder::Result built = b.build(&a.effect_);
            if (built != EffectBuilder::Result::OK) {
                out->builderResult_ = built;
                return r.fail(R::BUILD, built == EffectBuilder::Result::SIGNAL ? signalsAt : root);
            }
            return true;
        };
        if (read()) {
            *out = std::move(a);
            return Result::OK;
        }
        if (r.error == Result::BUILD && b.result() != EffectBuilder::Result::OK) { out->builderResult_ = b.result(); }
        if (where) { *where = std::move(r.where); }
        return r.error;
    }

    EffectAsset::Result EffectAsset::attachSheets(const SpriteSheet* const* sheets, uint32_t count) {
        if (count != sheetPaths_.size()) { return Result::SHEET; }
        for (Draw& d : draws_) {
            if (d.sheet == NONE) { continue; }
            const SpriteSheet* s = sheets[d.sheet];
            if (!s || !s->texture()) { return Result::SHEET; }
            const uint32_t first = s->find(d.sprite.view());
            if (first == SpriteSheet::NONE || d.draw.spriteCount > s->sprites().size() - first) { return Result::SPRITE; }
            d.draw.sheet = s;
            d.draw.firstSprite = first;
            d.strip.sheet = s;
            d.strip.sprite = first;
        }
        return Result::OK;
    }

    EffectAsset::Result EffectAsset::attachTextures(const Texture* const* textures, uint32_t count) {
        if (count != texturePaths_.size()) { return Result::TEXTURE; }
        for (uint32_t i = 0; i < count; ++i) { if (!textures[i]) { return Result::TEXTURE; } }
        for (Draw& d : draws_) {
            if (d.flowTexture != NONE) { d.surface.flowTexture = textures[d.flowTexture]; }
            if (d.dissolveTexture != NONE) { d.surface.dissolveTexture = textures[d.dissolveTexture]; }
            for (uint32_t i = 0; i < EffectScroll2D::MAX_PATTERNS; ++i) {
                if (d.patternTextures[i] != NONE) { d.surface.scroll.patterns[i].texture = textures[d.patternTextures[i]]; }
            }
        }
        return Result::OK;
    }

#endif // YR_EFFECT
}
