// 머리 스타일 애셋(yr_hair_style_asset.h, spec-33 H3g). YERM_HAIR 를 꺼도 이 파일은 짓습니다(거절만 함).
#include "yr_hair_style_asset.h"

#if !defined(YR_HAIR)

namespace yr {
    HairStyleAsset::Result HairStyleAsset::parse(const char*, size_t, HairStyleAsset* out, uint32_t* line) {
        *out = HairStyleAsset();
        if (line) { *line = 0; }
        return Result::NOT_BUILT;
    }

    String HairStyleAsset::write() const { return String(); }
    bool HairStyleAsset::build() { return false; }
}

#else

#include "../core/yr_json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace yr {
    namespace {
        constexpr float BIG = 1000.0f;
        /// 너무 큰 값으로 메모리를 다 쓰지 않게.
        constexpr uint32_t MAX_GUIDE_DENSITY = 4000, MAX_STRAND_DENSITY = 1000000, MAX_CLUMP_DENSITY = 60000, MAX_CUTS = 60000, MAX_PLANTS = 4096;

        /// HairPlant::Form 의 차례.
        constexpr const char* FORMS[] = { "ribbon", "round" };
        /// HairForm 의 차례.
        constexpr const char* HAIR_FORMS[] = { "strands", "clumps", "locks" };
        static_assert(sizeof(HAIR_FORMS) / sizeof(HAIR_FORMS[0]) == HAIR_FORM_COUNT, "꼴의 이름");

        /// 파일의 칸 전부. 읽기(Reader)와 쓰기(Writer)가 같은 목록을 돎 — 칸을 더할 때는 여기만.
        class Fields {
        public:
            template<class V, class A> static void all(V& v, A& a) {
                v.begin("head");
                v.numbers("radii", &a.groom.headRadii.x, 3, 0.01f, BIG);
                v.numbers("hairline", a.groom.hairline, HairGroom::HAIRLINE_KNOTS, -1.0f, 1.0f);
                v.end();
                v.begin("grow");
                v.count("guides", &a.grow.guideDensity, HairRoot::GUIDES, MAX_GUIDE_DENSITY);
                v.numbers("length", &a.grow.length, 1, 0.001f, BIG);
                v.numbers("frontLength", &a.grow.frontLength, 1, 0.001f, BIG);
                v.numbers("gravity", &a.grow.gravity, 1, -BIG, BIG);
                v.numbers("lift", &a.grow.lift, 1, 0.0f, BIG);
                v.numbers("volume", &a.grow.volume, 1, 0.0f, BIG);
                v.numbers("part", &a.groom.part, 1, -1.0f, 1.0f);
                v.end();
                v.begin("bangs");
                v.flag("enabled", &a.groom.bangs.enabled);
                v.numbers("start", &a.groom.bangs.start, 1, -1.0f, 1.0f);
                v.numbers("width", &a.groom.bangs.width, 1, 0.0f, 1.0f);
                v.numbers("length", &a.groom.bangs.length, 1, 0.001f, BIG);
                v.numbers("sweep", &a.groom.bangs.sweep, 1, 0.0f, 1.0f);
                v.numbers("guides", &a.groom.bangs.guideDetail, 1, 0.0f, 16.0f);
                v.numbers("clumps", &a.groom.bangs.clumpDetail, 1, 0.0f, 16.0f);
                v.end();
                v.ties(a.groom.ties);
                v.cuts(a.groom.cuts);
                v.plants(a.groom.plants);
                v.begin("scatter");
                v.flag("planted", &a.groom.planted);
                v.count("strands", &a.scatter.strandDensity, 1, MAX_STRAND_DENSITY);
                v.count("clumps", &a.scatter.clumpDensity, 1, MAX_CLUMP_DENSITY);
                v.seed("seed", &a.scatter.seed);
                v.end();
                v.begin("shape");
                v.numbers("clump", &a.shape.clump, 1, 0.0f, 1.0f);
                v.numbers("clumpPower", &a.shape.clumpPower, 1, 0.01f, BIG);
                v.numbers("splay", &a.shape.splay, 1, 0.0f, BIG);
                v.numbers("clumpLengthVary", &a.shape.clumpLengthVary, 1, 0.0f, 1.0f);
                v.numbers("strandLengthVary", &a.shape.strandLengthVary, 1, 0.0f, 1.0f);
                v.numbers("strandWidth", &a.shape.strandWidth, 1, 0.00001f, BIG);
                v.numbers("merge", &a.shape.merge, 1, 0.0f, 1.0f);
                v.numbers("mergeLow", &a.shape.mergeLow, 1, 0.0f, BIG);
                v.numbers("mergeHigh", &a.shape.mergeHigh, 1, 0.0f, BIG);
                v.numbers("mergeWidth", &a.shape.mergeWidth, 1, 0.0f, BIG);
                v.end();
                v.begin("motion");
                v.numbers("drag", &a.motion.drag, 1, 0.0f, BIG);
                v.numbers("hold", &a.motion.hold, 1, 0.0f, 100000.0f);
                v.numbers("bend", &a.motion.bend, 1, 0.0f, 100000.0f);
                v.numbers("follow", &a.motion.follow, 1, 0.0f, 1.0f);
                v.numbers("inertia", &a.motion.inertia, 1, 0.0f, 1.0f);
                v.end();
                v.begin("look");
                v.choice("form", &a.view.form, HAIR_FORMS, HAIR_FORM_COUNT);
                v.numbers("hairColor", &a.view.hairColor.x, 3, 0.0f, 1.0f);
                v.numbers("bandColor", &a.view.bandColor.x, 3, 0.0f, 1.0f);
                v.numbers("clumpTone", &a.view.clumpTone, 1, 0.0f, BIG);
                v.numbers("strandTone", &a.view.strandTone, 1, 0.0f, BIG);
                v.numbers("gloss", &a.view.gloss, 1, 0.0f, BIG);
                v.numbers("glossPower", &a.view.glossPower, 1, 0.01f, 10000.0f);
                v.numbers("clumpRound", &a.view.clumpRound, 1, 0.0f, BIG);
                v.numbers("rootOrder", &a.view.rootOrder, 1, 0.0f, BIG);
                v.end();
                // 색의 -1 은 머리색에서 자동(HairToon::automatic).
                v.begin("toon");
                v.flag("enabled", &a.view.toon.enabled);
                v.numbers("shadow", &a.view.toon.shadow.x, 3, -1.0f, 1.0f);
                v.numbers("light", &a.view.toon.light.x, 3, -1.0f, 1.0f);
                v.numbers("gloss", &a.view.toon.gloss.x, 3, -1.0f, 1.0f);
                v.numbers("shadowEdge", &a.view.toon.shadowEdge, 1, -1.0f, 2.0f);
                v.numbers("lightEdge", &a.view.toon.lightEdge, 1, -1.0f, 2.0f);
                v.numbers("glossEdge", &a.view.toon.glossEdge, 1, 0.0f, 2.0f);
                v.numbers("softness", &a.view.toon.softness, 1, 0.0f, 1.0f);
                v.numbers("outlineColor", &a.view.outlineColor.x, 3, -1.0f, 1.0f);
                v.numbers("outlineWidth", &a.view.outlineWidth, 1, 0.0f, 64.0f);
                v.numbers("outlineDepth", &a.view.outlineDepth, 1, 0.0f, BIG);
                v.end();
                v.begin("paint");
                v.flag("enabled", &a.view.paint.enabled);
                v.numbers("bristle", &a.view.paint.bristle, 1, 0.0f, BIG);
                v.numbers("variety", &a.view.paint.variety, 1, 0.0f, BIG);
                v.numbers("dry", &a.view.paint.dry, 1, 0.0f, BIG);
                v.end();
            }
            template<class V, class T> static void tie(V& v, T& t) {
                v.numbers("region", &t.region[0].x, 4, -BIG, BIG);
                v.numbers("region2", &t.region[1].x, 4, -BIG, BIG);
                v.numbers("position", &t.position.x, 3, -BIG, BIG);
                v.numbers("axis", &t.axis.x, 3, -BIG, BIG);
                v.numbers("radius", &t.radius, 1, 0.0001f, BIG);
                v.numbers("spread", &t.spread, 1, 0.0f, BIG);
            }
            template<class V, class T> static void cut(V& v, T& c) {
                v.numbers("at", &c.direction.x, 3, -2.0f, 2.0f);
                v.numbers("length", &c.length, 1, HairCut::SHORTEST, HairCut::LONGEST);
            }
            template<class V, class T> static void plant(V& v, T& p) {
                v.numbers("at", &p.direction.x, 3, -2.0f, 2.0f);
                v.numbers("radius", &p.radius, 1, HairPlant::SMALLEST, HairPlant::LARGEST);
                v.count("strands", &p.strands, 1, HairPlant::MAX_STRANDS);
                v.choice("form", &p.form, FORMS, 2);
                v.numbers("length", &p.length, 1, HairCut::SHORTEST, HairCut::LONGEST);
                v.numbers("comb", &p.comb.x, 3, -HairPlant::FARTHEST, HairPlant::FARTHEST);
            }
        };

        /// 있는 칸만 읽음. 처음 실패에서 멈춤(뒤의 부름은 아무것도 안 함).
        class Reader {
        public:
            explicit Reader(const Json& doc) : doc(doc) {}
            HairStyleAsset::Result result = HairStyleAsset::Result::OK;

            void begin(const char* key) {
                section = nullptr;
                used = 0;
                if (failed()) { return; }
                section = doc.find(key);
                if (!section) { return; }
                ++sections;
                if (!section->isObject()) { stop(HairStyleAsset::Result::NOT_OBJECT); }
            }
            void end() {
                if (section && used != section->size()) { stop(HairStyleAsset::Result::NOT_OBJECT); }
                section = nullptr;
            }
            /// 모르는 최상위 칸이 있는가까지 봄.
            void finish() {
                if (!failed() && sections != doc.size()) { stop(HairStyleAsset::Result::NOT_OBJECT); }
            }
            /// n 이 1 이면 수, 아니면 수 n 개의 배열.
            void numbers(const char* key, float* out, uint32_t n, float low, float high) {
                const Json* j = take(key);
                if (!j) { return; }
                if (n > 1 && (!j->isArray() || j->size() != n)) { stop(HairStyleAsset::Result::BAD_VALUE); return; }
                for (uint32_t i = 0; i < n; ++i) {
                    const Json& one = n > 1 ? j->at(i) : *j;
                    const float v = one.isNumber() ? one.asFloat() : NAN;
                    if (!(v >= low && v <= high)) { stop(HairStyleAsset::Result::BAD_VALUE); return; }
                    out[i] = v;
                }
            }
            void count(const char* key, uint32_t* out, uint32_t low, uint32_t high) {
                const Json* j = take(key);
                if (!j) { return; }
                if (!j->isUnsigned() || j->asUint64() < low || j->asUint64() > high) { stop(HairStyleAsset::Result::BAD_VALUE); return; }
                *out = uint32_t(j->asUint64());
            }
            void seed(const char* key, uint64_t* out) {
                const Json* j = take(key);
                if (!j) { return; }
                if (!j->isUnsigned()) { stop(HairStyleAsset::Result::BAD_VALUE); return; }
                *out = j->asUint64();
            }
            void flag(const char* key, bool* out) {
                const Json* j = take(key);
                if (!j) { return; }
                if (!j->isBool()) { stop(HairStyleAsset::Result::BAD_VALUE); return; }
                *out = j->asBool();
            }
            template<class E> void choice(const char* key, E* out, const char* const* names, uint32_t n) {
                const Json* j = take(key);
                if (!j) { return; }
                for (uint32_t i = 0; j->isString() && i < n; ++i) {
                    if (std::strcmp(j->asString(), names[i]) == 0) { *out = E(i); return; }
                }
                stop(HairStyleAsset::Result::BAD_VALUE);
            }
            void ties(Array<HairTie>& out) {
                if (failed()) { return; }
                const Json* list = doc.find("ties");
                if (!list) { return; }
                ++sections;
                if (!list->isArray() || list->size() > HairGroom::MAX_TIES) { stop(HairStyleAsset::Result::BAD_VALUE); return; }
                for (size_t i = 0; i < list->size() && !failed(); ++i) {
                    section = &list->at(i);
                    used = 0;
                    if (!section->isObject()) { stop(HairStyleAsset::Result::NOT_OBJECT); return; }
                    HairTie t;
                    Fields::tie(*this, t);
                    if (!failed() && !(t.axis.length() > 1e-6f)) { stop(HairStyleAsset::Result::BAD_VALUE); }
                    end();
                    out.pushBack(t);
                }
            }
            void cuts(Array<HairCut>& out) {
                if (failed()) { return; }
                const Json* list = doc.find("cuts");
                if (!list) { return; }
                ++sections;
                if (!list->isArray() || list->size() > MAX_CUTS) { stop(HairStyleAsset::Result::BAD_VALUE); return; }
                for (size_t i = 0; i < list->size() && !failed(); ++i) {
                    section = &list->at(i);
                    used = 0;
                    if (!section->isObject()) { stop(HairStyleAsset::Result::NOT_OBJECT); return; }
                    HairCut c;
                    Fields::cut(*this, c);
                    if (!failed() && !(c.direction.length() > 0.5f)) { stop(HairStyleAsset::Result::BAD_VALUE); }
                    end();
                    out.pushBack(c);
                }
            }
            void plants(Array<HairPlant>& out) {
                if (failed()) { return; }
                const Json* list = doc.find("plants");
                if (!list) { return; }
                ++sections;
                if (!list->isArray() || list->size() > MAX_PLANTS) { stop(HairStyleAsset::Result::BAD_VALUE); return; }
                for (size_t i = 0; i < list->size() && !failed(); ++i) {
                    section = &list->at(i);
                    used = 0;
                    if (!section->isObject()) { stop(HairStyleAsset::Result::NOT_OBJECT); return; }
                    HairPlant p;
                    Fields::plant(*this, p);
                    const float length = p.direction.length();
                    if (!failed() && !(length > 0.5f)) { stop(HairStyleAsset::Result::BAD_VALUE); }
                    if (!failed() && !(p.comb.length() <= HairPlant::FARTHEST)) { stop(HairStyleAsset::Result::BAD_VALUE); }
                    // 손으로 적은 방향은 고르되, 쓴 것을 다시 읽을 때 자리가 바뀌지 않게 단위면 그대로.
                    if (!failed() && std::fabs(length - 1.0f) > 1e-3f) { p.direction = p.direction.normal(); }
                    end();
                    out.pushBack(p);
                }
            }

        private:
            bool failed() const { return result != HairStyleAsset::Result::OK; }
            void stop(HairStyleAsset::Result r) {
                if (!failed()) { result = r; }
                section = nullptr;
            }
            const Json* take(const char* key) {
                const Json* j = section ? section->find(key) : nullptr;
                if (j) { ++used; }
                return j;
            }

            const Json& doc;
            const Json* section = nullptr;
            size_t used = 0, sections = 0;
        };

        /// 묶음마다 한 줄 — 손으로 고치기 좋게.
        class Writer {
        public:
            String text = "{";

            void begin(const char* key) {
                text += firstSection ? "\n  \"" : ",\n  \"";
                text += key;
                text += "\": {";
                firstSection = false;
                firstField = true;
            }
            void end() { text += " }"; }
            void finish() { text += "\n}\n"; }
            void numbers(const char* key, const float* v, uint32_t n, float, float) {
                name(key);
                if (n > 1) { text += "["; }
                for (uint32_t i = 0; i < n; ++i) {
                    if (i > 0) { text += ", "; }
                    // 다시 읽어 같은 float 이 되는 가장 짧은 글(Json 은 double 로 읽어 float 으로 줄임).
                    char buf[32];
                    for (int digits = 6; digits <= 9; ++digits) {
                        std::snprintf(buf, sizeof(buf), "%.*g", digits, double(v[i]));
                        if (float(std::strtod(buf, nullptr)) == v[i]) { break; }
                    }
                    text += buf;
                }
                if (n > 1) { text += "]"; }
            }
            void count(const char* key, const uint32_t* v, uint32_t, uint32_t) {
                const uint64_t wide = *v;
                seed(key, &wide);
            }
            void seed(const char* key, const uint64_t* v) {
                name(key);
                char buf[32];
                std::snprintf(buf, sizeof(buf), "%llu", static_cast<unsigned long long>(*v));
                text += buf;
            }
            void flag(const char* key, const bool* v) {
                name(key);
                text += *v ? "true" : "false";
            }
            template<class E> void choice(const char* key, const E* v, const char* const* names, uint32_t) {
                name(key);
                text += "\"";
                text += names[uint32_t(*v)];
                text += "\"";
            }
            void ties(const Array<HairTie>& list) {
                text += ",\n  \"ties\": [";
                for (size_t i = 0; i < list.size(); ++i) {
                    text += i > 0 ? ",\n    {" : "\n    {";
                    firstField = true;
                    Fields::tie(*this, list[i]);
                    text += " }";
                }
                text += list.empty() ? "]" : "\n  ]";
            }
            void cuts(const Array<HairCut>& list) {
                text += ",\n  \"cuts\": [";
                for (size_t i = 0; i < list.size(); ++i) {
                    text += i > 0 ? ",\n    {" : "\n    {";
                    firstField = true;
                    Fields::cut(*this, list[i]);
                    text += " }";
                }
                text += list.empty() ? "]" : "\n  ]";
            }
            void plants(const Array<HairPlant>& list) {
                text += ",\n  \"plants\": [";
                for (size_t i = 0; i < list.size(); ++i) {
                    text += i > 0 ? ",\n    {" : "\n    {";
                    firstField = true;
                    Fields::plant(*this, list[i]);
                    text += " }";
                }
                text += list.empty() ? "]" : "\n  ]";
            }

        private:
            void name(const char* key) {
                text += firstField ? " \"" : ", \"";
                text += key;
                text += "\": ";
                firstField = false;
            }
            bool firstSection = true, firstField = true;
        };
    }

    HairStyleAsset::Result HairStyleAsset::parse(const char* text, size_t size, HairStyleAsset* out, uint32_t* line) {
        *out = HairStyleAsset();
        if (line) { *line = 0; }
        size_t errorAt = 0;
        const Json doc = Json::parse(text, size, true, &errorAt);
        if (doc.isDiscarded()) {
            if (line) {
                *line = 1;
                for (size_t i = 0; i < errorAt && i < size; ++i) { if (text[i] == '\n') { ++*line; } }
            }
            return Result::JSON;
        }
        if (!doc.isObject()) { return Result::NOT_OBJECT; }
        HairStyleAsset a;
        Reader r(doc);
        Fields::all(r, a);
        r.finish();
        if (r.result != Result::OK) { return r.result; }
        *out = std::move(a);
        return Result::OK;
    }

    String HairStyleAsset::write() const {
        Writer w;
        Fields::all(w, *this);
        w.finish();
        return std::move(w.text);
    }

    bool HairStyleAsset::build() {
        return groom.grow(grow) && (groom.planted ? groom.plant(scatter.seed) : groom.scatter(scatter));
    }
}

#endif // YR_HAIR
