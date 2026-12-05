// 타임라인 JSON 애셋(spec-41 TL4). 형식은 yr_timeline_asset.h 머리 주석.
#include "yr_timeline_asset.h"
#include "../core/yr_hash_map.h"
#include "../core/yr_json.h"

#include <cmath>
#include <cstring>

namespace yr {

    namespace {
    /// 읽기 한 번의 이름표와 칸 읽기.
    class TimelineAssetReader {
    public:
        /// 칸이 이 이름들만 가짐.
        static bool onlyKeys(const Json& o, const char* const* keys, size_t n) {
            for (size_t i = 0; i < o.size(); ++i) {
                bool known = false;
                for (size_t k = 0; k < n && !known; ++k) { known = std::strcmp(o.keyAt(i), keys[k]) == 0; }
                if (!known) { return false; }
            }
            return true;
        }

        /// ms 칸 → ns(유한, 0 이상, 1e9 이하).
        static bool ms(const Json* v, uint64_t* ns) {
            if (!v || !v->isNumber()) { return false; }
            const double d = v->asDouble();
            if (!std::isfinite(d) || d < 0.0 || d > 1e9) { return false; }   // 1e9 ms ≈ 11.6 일(ns 가 넘치지 않게)
            *ns = uint64_t(std::llround(d * 1e6));
            return true;
        }

        /// 성분 수만큼의 수(배열, 성분이 1 이면 수 하나도).
        static bool floats(const Json* v, uint32_t components, float* out) {
            if (!v) { return false; }
            if (v->isNumber()) {
                if (components != 1) { return false; }
                out[0] = float(v->asDouble());
                return std::isfinite(out[0]);
            }
            if (!v->isArray() || v->size() != components) { return false; }
            for (uint32_t i = 0; i < components; ++i) {
                const Json& e = v->at(i);
                if (!e.isNumber()) { return false; }
                out[i] = float(e.asDouble());
                if (!std::isfinite(out[i])) { return false; }
            }
            return true;
        }

        /// "name" 칸 → id. 없거나 빈 글이면 false, 다른 이름이 같은 id 면 collision.
        bool name(const Json& o, uint32_t* id) {
            const Json* v = o.find("name");
            if (!v || !v->isString()) { return false; }
            size_t n = 0;
            const char* p = v->asString(&n);
            if (n == 0) { return false; }
            *id = timelineId(p, n);
            auto r = names.tryEmplace(*id, String(p, n));
            if (!r.second && StringView(*r.first) != StringView(p, n)) { collision = true; }
            return true;
        }

        HashMap<uint32_t, String> names;
        bool collision = false;
    };
    }

    TimelineAsset::Result TimelineAsset::parse(const char* source, size_t size, TimelineAsset* out, uint32_t* line) {
        *out = TimelineAsset();
        if (line) { *line = 0; }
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
        static const char* const TOP[] = { "length_ms", "loop", "events", "clips", "tracks" };
        static const char* const EVENT[] = { "name", "ms" };
        static const char* const CLIP[] = { "name", "start_ms", "end_ms", "timeline" };
        static const char* const TRACK[] = { "name", "components", "keys" };
        static const char* const KEY[] = { "ms", "value", "interp", "in", "out" };
        using R = TimelineAssetReader;
        if (!doc.isObject() || !R::onlyKeys(doc, TOP, 5)) { return Result::NOT_OBJECT; }
        TimelineAsset a;
        R reader;
        if (!R::ms(doc.find("length_ms"), &a.lengthNs_) || a.lengthNs_ == 0) { return Result::LENGTH; }
        if (const Json* loop = doc.find("loop")) {
            if (!loop->isString()) { return Result::LOOP; }
            const char* l = loop->asString();
            if (std::strcmp(l, "once") == 0) { a.loop_ = TimelineLoop::ONCE; }
            else if (std::strcmp(l, "repeat") == 0) { a.loop_ = TimelineLoop::REPEAT; }
            else if (std::strcmp(l, "pingpong") == 0) { a.loop_ = TimelineLoop::PINGPONG; }
            else { return Result::LOOP; }
        }
        if (const Json* events = doc.find("events")) {
            if (!events->isArray()) { return Result::BAD_EVENT; }
            for (size_t i = 0; i < events->size(); ++i) {
                const Json& e = events->at(i);
                TimelineEvent ev;
                if (!e.isObject() || !R::onlyKeys(e, EVENT, 2) || !reader.name(e, &ev.id) || !R::ms(e.find("ms"), &ev.timeNs)) {
                    return Result::BAD_EVENT;
                }
                a.events_.pushBack(ev);
            }
        }
        if (const Json* clips = doc.find("clips")) {
            if (!clips->isArray()) { return Result::BAD_CLIP; }
            for (size_t i = 0; i < clips->size(); ++i) {
                const Json& c = clips->at(i);
                Clip clip{ 0, 0, 0, Timeline::NONE };
                if (!c.isObject() || !R::onlyKeys(c, CLIP, 4) || !reader.name(c, &clip.id) || !R::ms(c.find("start_ms"), &clip.startNs)
                    || !R::ms(c.find("end_ms"), &clip.endNs)) {
                    return Result::BAD_CLIP;
                }
                if (const Json* sub = c.find("timeline")) {
                    size_t n = 0;
                    const char* p = sub->isString() ? sub->asString(&n) : nullptr;
                    if (!p || n == 0) { return Result::BAD_CLIP; }
                    const StringView path(p, n);
                    for (uint32_t s = 0; s < a.subPaths_.size() && clip.sub == Timeline::NONE; ++s) {
                        if (StringView(a.subPaths_[s]) == path) { clip.sub = s; }
                    }
                    if (clip.sub == Timeline::NONE) {
                        clip.sub = uint32_t(a.subPaths_.size());
                        a.subPaths_.pushBack(String(path));
                    }
                }
                a.clips_.pushBack(clip);
            }
        }
        if (const Json* tracks = doc.find("tracks")) {
            if (!tracks->isArray()) { return Result::BAD_TRACK; }
            for (size_t i = 0; i < tracks->size(); ++i) {
                const Json& t = tracks->at(i);
                Track track{ 0, 0, uint32_t(a.keys_.size()), 0 };
                if (!t.isObject() || !R::onlyKeys(t, TRACK, 3) || !reader.name(t, &track.id)) { return Result::BAD_TRACK; }
                const Json* comps = t.find("components");
                if (!comps || !comps->isInteger() || comps->asInt64() < 1 || comps->asInt64() > 4) { return Result::BAD_TRACK; }
                track.components = uint32_t(comps->asInt64());
                const Json* keys = t.find("keys");
                if (!keys || !keys->isArray()) { return Result::BAD_TRACK; }
                for (size_t k = 0; k < keys->size(); ++k) {
                    const Json& kj = keys->at(k);
                    TimelineKey key;
                    if (!kj.isObject() || !R::onlyKeys(kj, KEY, 5) || !R::ms(kj.find("ms"), &key.timeNs)
                        || !R::floats(kj.find("value"), track.components, key.value)) {
                        return Result::BAD_KEY;
                    }
                    if (const Json* interp = kj.find("interp")) {
                        if (!interp->isString()) { return Result::BAD_KEY; }
                        const char* s = interp->asString();
                        if (std::strcmp(s, "step") == 0) { key.interp = TimelineInterp::STEP; }
                        else if (std::strcmp(s, "linear") == 0) { key.interp = TimelineInterp::LINEAR; }
                        else if (std::strcmp(s, "hermite") == 0) { key.interp = TimelineInterp::HERMITE; }
                        else { return Result::BAD_KEY; }
                    }
                    if (kj.contains("in") && !R::floats(kj.find("in"), track.components, key.inTangent)) { return Result::BAD_KEY; }
                    if (kj.contains("out") && !R::floats(kj.find("out"), track.components, key.outTangent)) { return Result::BAD_KEY; }
                    a.keys_.pushBack(key);
                }
                track.keyCount = uint32_t(a.keys_.size()) - track.firstKey;
                a.tracks_.pushBack(track);
            }
        }
        if (reader.collision) { return Result::NAME_COLLISION; }
        *out = std::move(a);
        return Result::OK;
    }

    void TimelineAsset::dependencies(Array<AssetId>* out) const {
        for (const String& s : subPaths_) { out->pushBack(AssetId{ AssetType::TIMELINE, s.clone() }); }
    }

    TimelineAsset::Result TimelineAsset::attachSubs(const Timeline* const* subs, uint32_t count) {
        timeline_ = Timeline();
        builderResult_ = TimelineBuilder::Result::OK;
        if (count != subPaths_.size()) { return Result::SUB; }
        for (uint32_t i = 0; i < count; ++i) { if (!subs[i]) { return Result::SUB; } }
        TimelineBuilder b(lengthNs_, loop_);
        for (const TimelineEvent& e : events_) { b.event(e.timeNs, e.id); }
        for (const Clip& c : clips_) { b.clip(c.startNs, c.endNs, c.id, c.sub == Timeline::NONE ? nullptr : subs[c.sub]); }
        for (const Track& t : tracks_) {
            const uint32_t tr = b.track(t.id, t.components);
            for (uint32_t k = t.firstKey; k < t.firstKey + t.keyCount; ++k) {
                const TimelineKey& key = keys_[k];
                b.key(tr, key.timeNs, key.value, key.interp, key.inTangent, key.outTangent);
            }
        }
        builderResult_ = b.build(&timeline_);
        return builderResult_ == TimelineBuilder::Result::OK ? Result::OK : Result::BUILD;
    }
}
