#include "yr_anim_clip.h"

#include "../core/yr_model_asset.h"

#include <cmath>
#include <cstring>

namespace yr {

    namespace {
        uint64_t readTime(const AnimFileTime& t) { return (uint64_t(t.hi) << 32) | t.lo; }
        uint32_t components(AnimPath p) { return p == AnimPath::ROTATION ? 4u : 3u; }

        /// 3x4 행 우선 아핀 곱 c = a · b(c 는 a·b 와 겹치지 않음).
        inline void mul34(const float* a, const float* b, float* c) {
            for (int r = 0; r < 3; ++r) {
                const float a0 = a[r * 4 + 0], a1 = a[r * 4 + 1], a2 = a[r * 4 + 2], a3 = a[r * 4 + 3];
                c[r * 4 + 0] = a0 * b[0] + a1 * b[4] + a2 * b[8];
                c[r * 4 + 1] = a0 * b[1] + a1 * b[5] + a2 * b[9];
                c[r * 4 + 2] = a0 * b[2] + a1 * b[6] + a2 * b[10];
                c[r * 4 + 3] = a0 * b[3] + a1 * b[7] + a2 * b[11] + a3;
            }
        }

        /// 지역 = 이동 · 회전 · 크기 → 3x4.
        inline void trs34(const float* t, const float* q, const float* s, float* m) {
            const float x = q[0], y = q[1], z = q[2], w = q[3];
            const float x2 = x + x, y2 = y + y, z2 = z + z;
            const float xx = x * x2, yy = y * y2, zz = z * z2, xy = x * y2, xz = x * z2, yz = y * z2, wx = w * x2, wy = w * y2, wz = w * z2;
            m[0] = (1.0f - (yy + zz)) * s[0]; m[1] = (xy - wz) * s[1];          m[2] = (xz + wy) * s[2];          m[3] = t[0];
            m[4] = (xy + wz) * s[0];          m[5] = (1.0f - (xx + zz)) * s[1]; m[6] = (yz - wx) * s[2];          m[7] = t[1];
            m[8] = (xz - wy) * s[0];          m[9] = (yz + wx) * s[1];          m[10] = (1.0f - (xx + yy)) * s[2]; m[11] = t[2];
        }
    }

    // ---------------------------------------------------------------- AnimClipAsset

    StringView AnimClipAsset::targetName(uint32_t c) const noexcept {
        return StringView(strings_.data() + targetNameAt_[size_t(c) * 2], targetNameAt_[size_t(c) * 2 + 1]);
    }

    AnimClipAsset::Result AnimClipAsset::open(const uint8_t* data, size_t size, AnimClipAsset* out) {
        if (size < 8) { return Result::TRUNCATED; }
        AnimFileHeader h;
        std::memcpy(&h.magic, data, 4);
        std::memcpy(&h.version, data + 4, 4);
        if (h.magic != ANIM_FILE_MAGIC) { return Result::BAD_MAGIC; }
        if (h.version != ANIM_FILE_VERSION) { return Result::BAD_VERSION; }
        if (size < sizeof(AnimFileHeader)) { return Result::TRUNCATED; }
        std::memcpy(&h, data, sizeof(h));

        // 크기: 항마다 2^38 아래라 합이 넘치지 않습니다.
        const uint64_t chansAt = sizeof(AnimFileHeader);
        const uint64_t eventsAt = chansAt + uint64_t(h.channelCount) * sizeof(AnimFileChannel);
        const uint64_t timesAt = eventsAt + uint64_t(h.eventCount) * sizeof(AnimFileEvent);
        const uint64_t valuesAt = timesAt + uint64_t(h.timeCount) * sizeof(AnimFileTime);
        const uint64_t strAt = valuesAt + uint64_t(h.valueCount) * sizeof(float);
        const uint64_t end = strAt + ((uint64_t(h.stringBytes) + 3) & ~uint64_t(3));
        if (end > size) { return Result::TRUNCATED; }
        if (end < size) { return Result::CORRUPT; }
        const uint64_t length = readTime(h.length);
        if (length == 0 || h.loop > uint32_t(AnimLoop::PINGPONG)) { return Result::CORRUPT; }
        auto inStrings = [&](uint32_t offset, uint32_t len) { return uint64_t(offset) + len <= h.stringBytes; };
        if (!inStrings(h.nameOffset, h.nameLength)) { return Result::CORRUPT; }

        AnimClipAsset a;
        a.lengthNs_ = length;
        a.loop_ = AnimLoop(h.loop);
        a.strings_.assign(reinterpret_cast<const char*>(data + strAt), h.stringBytes);
        a.name_.assign(a.strings_.data() + h.nameOffset, h.nameLength);
        a.times_.resize(h.timeCount);
        for (uint32_t i = 0; i < h.timeCount; ++i) {
            AnimFileTime t;
            std::memcpy(&t, data + timesAt + uint64_t(i) * sizeof(t), sizeof(t));
            a.times_[i] = readTime(t);
            if (a.times_[i] > length) { return Result::CORRUPT; }
        }
        a.values_.resize(h.valueCount);
        if (h.valueCount) { std::memcpy(a.values_.data(), data + valuesAt, size_t(h.valueCount) * sizeof(float)); }
        for (float v : a.values_) { if (!std::isfinite(v)) { return Result::CORRUPT; } }
        a.channels_.resize(h.channelCount);
        a.targetNameAt_.resize(size_t(h.channelCount) * 2);
        for (uint32_t i = 0; i < h.channelCount; ++i) {
            AnimFileChannel f;
            std::memcpy(&f, data + chansAt + uint64_t(i) * sizeof(f), sizeof(f));
            if (f.path > uint32_t(AnimPath::SCALE) || f.interp > uint32_t(AnimInterp::CUBIC) || f.keyCount == 0) { return Result::CORRUPT; }
            if (!inStrings(f.targetNameOffset, f.targetNameLength)) { return Result::CORRUPT; }
            const uint64_t vals = uint64_t(f.keyCount) * components(AnimPath(f.path)) * (f.interp == uint32_t(AnimInterp::CUBIC) ? 3u : 1u);
            if (uint64_t(f.firstTime) + f.keyCount > h.timeCount || uint64_t(f.firstValue) + vals > h.valueCount) { return Result::CORRUPT; }
            for (uint32_t k = 1; k < f.keyCount; ++k) {
                if (a.times_[f.firstTime + k] <= a.times_[f.firstTime + k - 1]) { return Result::CORRUPT; }
            }
            AnimChannel& c = a.channels_[i];
            c.targetId = f.targetId;
            c.targetNode = f.targetNode;
            c.path = AnimPath(f.path);
            c.interp = AnimInterp(f.interp);
            c.keyCount = f.keyCount;
            c.firstTime = f.firstTime;
            c.firstValue = f.firstValue;
            a.targetNameAt_[size_t(i) * 2] = f.targetNameOffset;
            a.targetNameAt_[size_t(i) * 2 + 1] = f.targetNameLength;
        }
        TimelineBuilder builders[3] = { TimelineBuilder(length, TimelineLoop::ONCE), TimelineBuilder(length, TimelineLoop::REPEAT),
                                        TimelineBuilder(length, TimelineLoop::PINGPONG) };
        uint64_t prev = 0;
        for (uint32_t i = 0; i < h.eventCount; ++i) {
            AnimFileEvent f;
            std::memcpy(&f, data + eventsAt + uint64_t(i) * sizeof(f), sizeof(f));
            const uint64_t t = readTime(f.time);
            if (t > length || t < prev || !inStrings(f.nameOffset, f.nameLength)) { return Result::CORRUPT; }
            prev = t;
            for (TimelineBuilder& b : builders) { b.event(t, f.id); }
        }
        for (uint32_t l = 0; l < 3; ++l) {
            if (builders[l].build(&a.timelines_[l]) != TimelineBuilder::Result::OK) { return Result::CORRUPT; }
        }
        *out = static_cast<AnimClipAsset&&>(a);
        return Result::OK;
    }

    // ---------------------------------------------------------------- AnimRig

    uint32_t AnimRig::addNode(StringView name, uint32_t parent, const float* translation, const float* rotation, const float* scale) {
        const uint32_t self = uint32_t(parents_.size());
        if (parent != ANIM_FILE_NONE && parent >= self) { return ANIM_FILE_NONE; }
        parents_.pushBack(parent);
        nameIds_.pushBack(animNameId(name.data(), uint32_t(name.size())));
        for (int k = 0; k < 3; ++k) { restT_.pushBack(translation[k]); restS_.pushBack(scale[k]); }
        for (int k = 0; k < 4; ++k) { restR_.pushBack(rotation[k]); }
        return self;
    }

    bool AnimRig::fromModel(const ModelAsset& model, AnimRig* out) {
        AnimRig r;
        for (uint32_t i = 0; i < model.nodeCount(); ++i) {
            const ModelNode& n = model.node(i);
            r.addNode(StringView(n.name.data(), n.name.size()), n.parent, n.translation, n.rotation, n.scale);
        }
        for (uint32_t s = 0; s < model.skinCount(); ++s) {
            const ModelSkin& ms = model.skin(s);
            Skin sk;
            sk.joints = ms.joints.clone();
            sk.inverseBinds.resize(ms.joints.size() * 12);
            for (size_t j = 0; j < ms.joints.size(); ++j) {
                const float* m = ms.inverseBinds.data() + j * 16;
                if (std::fabs(m[12]) > 1e-5f || std::fabs(m[13]) > 1e-5f || std::fabs(m[14]) > 1e-5f || std::fabs(m[15] - 1.0f) > 1e-5f) { return false; }
                std::memcpy(sk.inverseBinds.data() + j * 12, m, 12 * sizeof(float));
            }
            r.skins_.pushBack(static_cast<Skin&&>(sk));
        }
        *out = static_cast<AnimRig&&>(r);
        return true;
    }

    uint32_t AnimRig::findUnique(uint32_t nameId) const noexcept {
        uint32_t found = ANIM_FILE_NONE;
        for (uint32_t i = 0; i < uint32_t(nameIds_.size()); ++i) {
            if (nameIds_[i] != nameId) { continue; }
            if (found != ANIM_FILE_NONE) { return ANIM_FILE_NONE; }
            found = i;
        }
        return found;
    }

    uint32_t AnimRig::find(StringView name) const noexcept { return findUnique(animNameId(name.data(), uint32_t(name.size()))); }

    // ---------------------------------------------------------------- AnimPlayer

    void AnimPlayer::setRig(const AnimRig* rig) {
        rig_ = rig;
        clip_ = nullptr;
        bound_ = 0;
        player_.setTimeline(nullptr);
        target_.clear();
        cursor_.clear();
        exposed_.clear();
        fadeClip_ = nullptr;
        fadePlayer_.setTimeline(nullptr);
        fadeLength_ = fadeElapsed_ = 0;
        if (!rig) { poseT_.clear(); poseR_.clear(); poseS_.clear(); model_.clear(); palette_.clear(); paletteAt_.clear(); return; }
        poseT_ = rig->restTranslation().clone();
        poseR_ = rig->restRotation().clone();
        poseS_ = rig->restScale().clone();
        model_.resize(size_t(rig->nodeCount()) * 12);
        paletteAt_.resize(rig->skinCount());
        uint32_t joints = 0;
        for (uint32_t s = 0; s < rig->skinCount(); ++s) { paletteAt_[s] = joints; joints += uint32_t(rig->skin(s).joints.size()); }
        palette_.resize(size_t(joints) * 12);
        build();
    }

    void AnimPlayer::setClip(const AnimClipAsset* clip, AnimLoop loop) {
        if (!rig_) { return; }
        clip_ = clip;
        bound_ = 0;
        target_.clear();
        cursor_.clear();
        fadeClip_ = nullptr;   // 섞기를 끊음(crossFade 는 이 뒤에 다시 놓음)
        fadePlayer_.setTimeline(nullptr);
        fadeLength_ = fadeElapsed_ = 0;
        if (!clip) { player_.setTimeline(nullptr); return; }
        player_.setTimeline(&clip->timeline(loop));
        const uint32_t n = uint32_t(clip->channels().size());
        target_.resize(n);
        cursor_.resize(n);
        for (uint32_t c = 0; c < n; ++c) {
            const AnimChannel& ch = clip->channels()[c];
            uint32_t node = rig_->findUnique(ch.targetId);
            if (node == NONE && ch.targetNode < rig_->nodeCount()) { node = ch.targetNode; }
            target_[c] = node;
            cursor_[c] = 0;
            if (node != NONE) { ++bound_; }
        }
    }

    void AnimPlayer::crossFade(const AnimClipAsset* clip, AnimLoop loop, uint64_t durationNs) {
        if (!rig_) { return; }
        const int32_t speed = player_.speed();
        if (durationNs == 0) {
            setClip(clip, loop);
            player_.setSpeed(speed);
            if (clip) { player_.play(); }
            return;
        }
        // 이전 층: 섞는 중이거나 클립이 없으면 지금 자세를 고정 출발점으로, 아니면 지금 클립을 그대로(시각·속도·커서째) 옮김
        const AnimClipAsset* fromClip = nullptr;
        TimelinePlayer fromPlayer;
        Array<uint32_t> fromTarget, fromCursor;
        Array<float> fromT, fromR, fromS;
        if (fadeLength_ || !clip_) {
            fromT = poseT_.clone();
            fromR = poseR_.clone();
            fromS = poseS_.clone();
        }
        else {
            fromClip = clip_;
            fromPlayer = static_cast<TimelinePlayer&&>(player_);
            fromTarget = static_cast<Array<uint32_t>&&>(target_);
            fromCursor = static_cast<Array<uint32_t>&&>(cursor_);
            fromT.resize(poseT_.size());
            fromR.resize(poseR_.size());
            fromS.resize(poseS_.size());
        }
        setClip(clip, loop);   // 섞기를 끊으므로 아래에서 다시 놓음
        player_.setSpeed(speed);
        if (clip) { player_.play(); }
        fadeClip_ = fromClip;
        fadePlayer_ = static_cast<TimelinePlayer&&>(fromPlayer);
        fadeTarget_ = static_cast<Array<uint32_t>&&>(fromTarget);
        fadeCursor_ = static_cast<Array<uint32_t>&&>(fromCursor);
        fadeT_ = static_cast<Array<float>&&>(fromT);
        fadeR_ = static_cast<Array<float>&&>(fromR);
        fadeS_ = static_cast<Array<float>&&>(fromS);
        fadeElapsed_ = 0;
        fadeLength_ = durationNs;
    }

    void AnimPlayer::advance(uint64_t dtNs) {
        if (!outer_) { player_.update(dtNs); }
        if (fadeLength_) {
            if (fadeClip_) { fadePlayer_.update(dtNs); }
            fadeElapsed_ += dtNs;
            if (fadeElapsed_ >= fadeLength_) {   // 다 넘어감: 이전 층을 버림
                fadeClip_ = nullptr;
                fadePlayer_.setTimeline(nullptr);
                fadeLength_ = fadeElapsed_ = 0;
            }
        }
    }

    void AnimPlayer::sample() {
        if (!rig_) { return; }
        uint64_t t = 0;
        if (outer_) {
            if (!outer_->instanceTime(outerInstance_, &t)) { return; }
        }
        else { t = player_.time(); }
        const size_t nodes = rig_->nodeCount();
        // 층 0 = 크로스페이드의 이전 클립(살아 있을 때만 — 고정 출발점이면 fade* 그대로), 층 1 = 지금 클립. 같은 샘플링을 층마다.
        for (uint32_t layer = fadeClip_ ? 0u : 1u; layer < 2; ++layer) {
            const AnimClipAsset* const lclip = layer ? clip_ : fadeClip_;
            const uint64_t lt = layer ? t : fadePlayer_.time();
            float* const LT = layer ? poseT_.data() : fadeT_.data();
            float* const LR = layer ? poseR_.data() : fadeR_.data();
            float* const LS = layer ? poseS_.data() : fadeS_.data();
            const uint32_t* const ltarget = layer ? target_.data() : fadeTarget_.data();
            uint32_t* const lcursor = layer ? cursor_.data() : fadeCursor_.data();
            std::memcpy(LT, rig_->restTranslation().data(), nodes * 3 * sizeof(float));
            std::memcpy(LR, rig_->restRotation().data(), nodes * 4 * sizeof(float));
            std::memcpy(LS, rig_->restScale().data(), nodes * 3 * sizeof(float));
            if (!lclip) { continue; }
            const uint64_t* const times = lclip->times().data();
            const float* const values = lclip->values().data();
            const AnimChannel* const chans = lclip->channels().data();
            const uint32_t n = uint32_t(lclip->channels().size());
            for (uint32_t c = 0; c < n; ++c) {
                const uint32_t node = ltarget[c];
                if (node == NONE) { continue; }
                const AnimChannel& ch = chans[c];
                const uint64_t* kt = times + ch.firstTime;
                const uint32_t keys = ch.keyCount;
                const uint32_t comps = ch.path == AnimPath::ROTATION ? 4u : 3u;
                float* dst = ch.path == AnimPath::TRANSLATION ? LT + size_t(node) * 3
                           : ch.path == AnimPath::ROTATION ? LR + size_t(node) * 4 : LS + size_t(node) * 3;
                const bool cubic = ch.interp == AnimInterp::CUBIC;
                const uint32_t stride = cubic ? comps * 3 : comps;
                const float* kv = values + ch.firstValue + (cubic ? comps : 0);   // 키 k 의 값 = kv + k * stride
                // 키 찾기: 지난 키부터 앞으로(재생은 보통 몇 키 안), 뒤로 갔거나 멀면 이분
                uint32_t k = lcursor[c];
                if (k >= keys || lt < kt[k] || (k + 4 < keys && kt[k + 4] <= lt)) {
                    uint32_t lo = 0, hi = keys;   // 첫 kt[i] > lt 의 i
                    while (lo < hi) { const uint32_t mid = (lo + hi) >> 1; if (kt[mid] <= lt) { lo = mid + 1; } else { hi = mid; } }
                    k = lo ? lo - 1 : 0;
                }
                else { while (k + 1 < keys && kt[k + 1] <= lt) { ++k; } }
                lcursor[c] = k;
                const float* a = kv + size_t(k) * stride;
                if (lt <= kt[0] || k + 1 >= keys || ch.interp == AnimInterp::STEP) {
                    for (uint32_t i = 0; i < comps; ++i) { dst[i] = a[i]; }
                    continue;
                }
                const float* b = a + stride;
                const uint64_t span = kt[k + 1] - kt[k];
                const float u = float(double(lt - kt[k]) / double(span));
                if (!cubic) {
                    if (comps == 4) {
                        // nlerp(짧은 길)
                        const float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
                        const float sb = d < 0.0f ? -u : u, sa = 1.0f - u;
                        float q[4], len = 0.0f;
                        for (int i = 0; i < 4; ++i) { q[i] = a[i] * sa + b[i] * sb; len += q[i] * q[i]; }
                        const float inv = len > 0.0f ? 1.0f / std::sqrt(len) : 0.0f;
                        for (int i = 0; i < 4; ++i) { dst[i] = q[i] * inv; }
                    }
                    else { for (uint32_t i = 0; i < 3; ++i) { dst[i] = a[i] + (b[i] - a[i]) * u; } }
                    continue;
                }
                // 에르미트(기울기 값/초 × 구간 초): a - comps 가 들어오는 기울기, a + comps 가 나가는 기울기
                const float dt = float(double(span) * 1e-9);
                const float u2 = u * u, u3 = u2 * u;
                const float h00 = 2 * u3 - 3 * u2 + 1, h10 = u3 - 2 * u2 + u, h01 = -2 * u3 + 3 * u2, h11 = u3 - u2;
                const float* outA = a + comps;
                const float* inB = b - comps;
                float len = 0.0f;
                for (uint32_t i = 0; i < comps; ++i) {
                    dst[i] = h00 * a[i] + h10 * dt * outA[i] + h01 * b[i] + h11 * dt * inB[i];
                    len += dst[i] * dst[i];
                }
                if (comps == 4) {
                    const float inv = len > 0.0f ? 1.0f / std::sqrt(len) : 0.0f;
                    for (int i = 0; i < 4; ++i) { dst[i] *= inv; }
                }
            }
        }
        if (fadeLength_) {   // 섞기: 이전 층 → 지금, 무게 w(이동·크기 선형, 회전 nlerp 짧은 길)
            const float w = float(double(fadeElapsed_) / double(fadeLength_)), v = 1.0f - w;
            float* const pt = poseT_.data();
            float* const pr = poseR_.data();
            float* const ps = poseS_.data();
            const float* const ft = fadeT_.data();
            const float* const fr = fadeR_.data();
            const float* const fs = fadeS_.data();
            for (size_t i = 0; i < nodes * 3; ++i) {
                pt[i] = ft[i] * v + pt[i] * w;
                ps[i] = fs[i] * v + ps[i] * w;
            }
            for (size_t n = 0; n < nodes; ++n) {
                const float* a = fr + n * 4;
                float* b = pr + n * 4;
                const float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
                const float sb = d < 0.0f ? -w : w;
                float q[4], len = 0.0f;
                for (int i = 0; i < 4; ++i) { q[i] = a[i] * v + b[i] * sb; len += q[i] * q[i]; }
                const float inv = len > 0.0f ? 1.0f / std::sqrt(len) : 0.0f;
                for (int i = 0; i < 4; ++i) { b[i] = q[i] * inv; }
            }
        }
        for (Exposed& e : exposed_) {
            std::memcpy(e.sampled.translation, poseT_.data() + size_t(e.node) * 3, sizeof(e.sampled.translation));
            std::memcpy(e.sampled.rotation, poseR_.data() + size_t(e.node) * 4, sizeof(e.sampled.rotation));
            std::memcpy(e.sampled.scale, poseS_.data() + size_t(e.node) * 3, sizeof(e.sampled.scale));
        }
    }

    void AnimPlayer::build() {
        if (!rig_) { return; }
        for (const Exposed& e : exposed_) {
            if (!e.mask) { continue; }
            if (e.mask & WRITE_TRANSLATION) { std::memcpy(poseT_.data() + size_t(e.node) * 3, e.written.translation, sizeof(e.written.translation)); }
            if (e.mask & WRITE_ROTATION) { std::memcpy(poseR_.data() + size_t(e.node) * 4, e.written.rotation, sizeof(e.written.rotation)); }
            if (e.mask & WRITE_SCALE) { std::memcpy(poseS_.data() + size_t(e.node) * 3, e.written.scale, sizeof(e.written.scale)); }
        }
        const uint32_t nodes = rig_->nodeCount();
        float local[12];
        for (uint32_t i = 0; i < nodes; ++i) {
            float* m = model_.data() + size_t(i) * 12;
            const uint32_t p = rig_->parent(i);
            if (p == NONE) { trs34(poseT_.data() + size_t(i) * 3, poseR_.data() + size_t(i) * 4, poseS_.data() + size_t(i) * 3, m); continue; }
            trs34(poseT_.data() + size_t(i) * 3, poseR_.data() + size_t(i) * 4, poseS_.data() + size_t(i) * 3, local);
            mul34(model_.data() + size_t(p) * 12, local, m);
        }
        for (uint32_t s = 0; s < rig_->skinCount(); ++s) {
            const AnimRig::Skin& sk = rig_->skin(s);
            float* out = palette_.data() + size_t(paletteAt_[s]) * 12;
            for (size_t j = 0; j < sk.joints.size(); ++j) {
                mul34(model_.data() + size_t(sk.joints[j]) * 12, sk.inverseBinds.data() + j * 12, out + j * 12);
            }
        }
    }

    uint32_t AnimPlayer::expose(uint32_t node, AnimAccess access) {
        if (!rig_ || node >= rig_->nodeCount()) { return NONE; }
        for (uint32_t h = 0; h < uint32_t(exposed_.size()); ++h) {
            if (exposed_[h].node != node) { continue; }
            if (access == AnimAccess::READ_WRITE) { exposed_[h].access = access; }
            return h;
        }
        Exposed e;
        e.node = node;
        e.access = access;
        std::memcpy(e.sampled.translation, poseT_.data() + size_t(node) * 3, sizeof(e.sampled.translation));
        std::memcpy(e.sampled.rotation, poseR_.data() + size_t(node) * 4, sizeof(e.sampled.rotation));
        std::memcpy(e.sampled.scale, poseS_.data() + size_t(node) * 3, sizeof(e.sampled.scale));
        exposed_.pushBack(e);
        return uint32_t(exposed_.size() - 1);
    }

    bool AnimPlayer::write(uint32_t h, const AnimJointValue& value, uint8_t mask) {
        Exposed& e = exposed_[h];
        if (e.access != AnimAccess::READ_WRITE) { return false; }
        e.written = value;
        e.mask = uint8_t(mask & WRITE_ALL);
        return true;
    }
}
