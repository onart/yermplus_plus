// 3D 애니메이션 클립·재생기(spec-58 AN1·AN2, src/scene/yr_anim_clip.cpp·yr_gltf_import.cpp 의 골격·클립 내기) 단위 시험. GPU 없음.
// 본 것: 손으로 지은 .yranim 의 열기·거절, 샘플링(첫 키 앞·키 위·사이·마지막 뒤, 이동 선형·회전 nlerp 짧은 길·크기 계단·에르미트),
// 계층 행렬(부모 · 지역)과 관절 행렬(모델 · 역바인드), 사건 열이 같은 사건의 Timeline + TimelinePlayer 와 같음(반복 꼴 셋·거꾸로·큰 dt),
// 열린 꼴(READ·READ_WRITE 를 열어도 행렬이 닫힌 꼴과 비트까지 같음, 덮어쓰기가 자식까지, release 뒤 같음), 바깥 타임라인 하위 클립 따라가기,
// 크로스페이드(AN5 — 시작·중간·끝·사건·고정 출발점·길이 0), 이름 묶기(겹치면 번호로), glTF 샘플(RiggedSimple·CesiumMan·Fox)을 bakeGltf 로 구워 모델 골격·클립이 cgltf 원본과 맞음.
#include "../../../src/scene/yr_anim_clip.h"
#include "../../../src/scene/yr_gltf_import.h"
#include "../../../src/core/yr_model_asset.h"
#include "../../../src/core/yr_mesh_format.h"
#include "../../../externals/cgltf/cgltf.h"
#include "../../gpu/skin_mover_glb.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

using namespace yr;

namespace {
    int failures = 0;
    void expect(bool ok, const char* what) {
        if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
    }
    bool near(float a, float b, float eps = 1e-5f) { return std::fabs(a - b) <= eps; }

    // ---- 손 클립 쓰기
    struct ChanSpec {
        const char* target;
        uint32_t node;
        AnimPath path;
        AnimInterp interp;
        Array<uint64_t> times;
        Array<float> values;
    };
    struct EventSpec { uint64_t t; const char* name; };

    Array<uint8_t> writeClip(uint64_t length, AnimLoop loop, const Array<ChanSpec>& chans, const Array<EventSpec>& events) {
        String strings;
        auto add = [&](const char* s, uint32_t* off, uint32_t* len) { *off = uint32_t(strings.size()); *len = uint32_t(std::strlen(s)); strings += s; };
        Array<AnimFileChannel> fc;
        Array<AnimFileTime> ft;
        Array<float> fv;
        for (const ChanSpec& c : chans) {
            AnimFileChannel f{};
            add(c.target, &f.targetNameOffset, &f.targetNameLength);
            f.targetId = animNameId(c.target, uint32_t(std::strlen(c.target)));
            f.targetNode = c.node; f.path = uint32_t(c.path); f.interp = uint32_t(c.interp);
            f.keyCount = uint32_t(c.times.size()); f.firstTime = uint32_t(ft.size()); f.firstValue = uint32_t(fv.size());
            for (uint64_t t : c.times) { ft.pushBack(AnimFileTime{ uint32_t(t), uint32_t(t >> 32) }); }
            for (float v : c.values) { fv.pushBack(v); }
            fc.pushBack(f);
        }
        Array<AnimFileEvent> fe;
        for (const EventSpec& e : events) {
            AnimFileEvent f{};
            f.time = AnimFileTime{ uint32_t(e.t), uint32_t(e.t >> 32) };
            f.id = animNameId(e.name, uint32_t(std::strlen(e.name)));
            add(e.name, &f.nameOffset, &f.nameLength);
            fe.pushBack(f);
        }
        AnimFileHeader h{};
        h.magic = ANIM_FILE_MAGIC; h.version = ANIM_FILE_VERSION;
        h.length = AnimFileTime{ uint32_t(length), uint32_t(length >> 32) };
        h.loop = uint32_t(loop);
        h.channelCount = uint32_t(fc.size()); h.eventCount = uint32_t(fe.size()); h.timeCount = uint32_t(ft.size()); h.valueCount = uint32_t(fv.size());
        add("clip", &h.nameOffset, &h.nameLength);
        h.stringBytes = uint32_t(strings.size());
        Array<uint8_t> out;
        auto put = [&](const void* p, size_t n) { out.insert(out.end(), (const uint8_t*)p, (const uint8_t*)p + n); };
        put(&h, sizeof(h));
        put(fc.data(), fc.size() * sizeof(AnimFileChannel));
        put(fe.data(), fe.size() * sizeof(AnimFileEvent));
        put(ft.data(), ft.size() * sizeof(AnimFileTime));
        put(fv.data(), fv.size() * sizeof(float));
        put(strings.data(), strings.size());
        while (out.size() % 4) { out.pushBack(0); }
        return out;
    }

    template<class... F> Array<float> fl(F... v) { Array<float> a; (a.pushBack(float(v)), ...); return a; }
    template<class... T> Array<uint64_t> tm(T... v) { Array<uint64_t> a; (a.pushBack(uint64_t(v)), ...); return a; }

    // hits 를 "e3.12+ >0.7-" 꼴로(인스턴스.id 는 FNV 라 길어 index 를 씀).
    String hitsText(const Array<TimelineHit>& hits) {
        String s;
        for (const TimelineHit& h : hits) {
            char b[64];
            const char k = h.kind == TimelineHit::Kind::EVENT ? 'e' : (h.kind == TimelineHit::Kind::ENTER ? '>' : '<');
            std::snprintf(b, sizeof(b), "%s%c%u.%u.%08x%c", s.empty() ? "" : " ", k, h.instance, h.index, h.id, h.direction > 0 ? '+' : '-');
            s += b;
        }
        return s;
    }

    const float IDQ[4] = { 0, 0, 0, 1 };
    const float ONE3[3] = { 1, 1, 1 };
    const float ZERO3[3] = { 0, 0, 0 };

    /// 노드 셋 사슬: root(0) → arm(1) → hand(2), 그리고 arm 과 이름이 겹치는 dup(3)·이름 없는 노드(4).
    void makeRig(AnimRig* r) {
        const float t1[3] = { 0, 1, 0 }, t2[3] = { 0, 0.5f, 0 };
        r->addNode("root", ANIM_FILE_NONE, ZERO3, IDQ, ONE3);
        r->addNode("arm", 0, t1, IDQ, ONE3);
        r->addNode("hand", 1, t2, IDQ, ONE3);
        r->addNode("dup", 0, ZERO3, IDQ, ONE3);
        r->addNode("dup", 0, ZERO3, IDQ, ONE3);
    }

    void normalize4(float* q) { const float l = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]); for (int i = 0; i < 4; ++i) { q[i] /= l; } }

    // ---------------------------------------------------------------- 시험
    void testOpenReject() {
        Array<ChanSpec> ch;
        ch.pushBack(ChanSpec{ "arm", 1, AnimPath::TRANSLATION, AnimInterp::LINEAR, tm(0, 100), fl(0, 0, 0, 1, 2, 3) });
        Array<EventSpec> ev;
        const Array<uint8_t> good = writeClip(100, AnimLoop::REPEAT, ch, ev);
        AnimClipAsset a;
        expect(AnimClipAsset::open(good.data(), good.size(), &a) == AnimClipAsset::Result::OK, "open good");
        expect(a.length() == 100 && a.channels().size() == 1 && a.name() == "clip", "open fields");
        expect(a.targetName(0) == StringView("arm", 3), "target name");
        Array<uint8_t> bad = good.clone(); bad[0] ^= 1;
        expect(AnimClipAsset::open(bad.data(), bad.size(), &a) == AnimClipAsset::Result::BAD_MAGIC, "bad magic");
        bad = good.clone(); bad[4] = 9;
        expect(AnimClipAsset::open(bad.data(), bad.size(), &a) == AnimClipAsset::Result::BAD_VERSION, "bad version");
        expect(AnimClipAsset::open(good.data(), good.size() - 4, &a) == AnimClipAsset::Result::TRUNCATED, "truncated");
        bad = good.clone(); bad.pushBack(0); bad.pushBack(0); bad.pushBack(0); bad.pushBack(0);
        expect(AnimClipAsset::open(bad.data(), bad.size(), &a) == AnimClipAsset::Result::CORRUPT, "trailing");
        Array<ChanSpec> ch2;
        ch2.pushBack(ChanSpec{ "arm", 1, AnimPath::TRANSLATION, AnimInterp::LINEAR, tm(50, 50), fl(0, 0, 0, 1, 2, 3) });
        bad = writeClip(100, AnimLoop::REPEAT, ch2, ev);
        expect(AnimClipAsset::open(bad.data(), bad.size(), &a) == AnimClipAsset::Result::CORRUPT, "keys not increasing");
        Array<ChanSpec> ch3;
        ch3.pushBack(ChanSpec{ "arm", 1, AnimPath::TRANSLATION, AnimInterp::LINEAR, tm(0, 200), fl(0, 0, 0, 1, 2, 3) });
        bad = writeClip(100, AnimLoop::REPEAT, ch3, ev);
        expect(AnimClipAsset::open(bad.data(), bad.size(), &a) == AnimClipAsset::Result::CORRUPT, "key past length");
        bad = writeClip(0, AnimLoop::REPEAT, ch, ev);
        expect(AnimClipAsset::open(bad.data(), bad.size(), &a) == AnimClipAsset::Result::CORRUPT, "length 0");
        Array<ChanSpec> ch4;
        ch4.pushBack(ChanSpec{ "arm", 1, AnimPath::ROTATION, AnimInterp::LINEAR, tm(0, 100), fl(0, 0, 0, 1, 0, 0) });   // 회전 값 모자람
        bad = writeClip(100, AnimLoop::REPEAT, ch4, ev);
        expect(AnimClipAsset::open(bad.data(), bad.size(), &a) == AnimClipAsset::Result::CORRUPT, "values short");
        Array<ChanSpec> ch5;
        ch5.pushBack(ChanSpec{ "arm", 1, AnimPath::TRANSLATION, AnimInterp::LINEAR, tm(0, 100), fl(0, 0, 0, 1, NAN, 3) });
        bad = writeClip(100, AnimLoop::REPEAT, ch5, ev);
        expect(AnimClipAsset::open(bad.data(), bad.size(), &a) == AnimClipAsset::Result::CORRUPT, "nan value");
        Array<EventSpec> ev2; ev2.pushBack(EventSpec{ 60, "a" }); ev2.pushBack(EventSpec{ 50, "b" });
        bad = writeClip(100, AnimLoop::REPEAT, ch, ev2);
        expect(AnimClipAsset::open(bad.data(), bad.size(), &a) == AnimClipAsset::Result::CORRUPT, "events out of order");
    }

    void testSample() {
        AnimRig rig; makeRig(&rig);
        // 회전 키: 0 → +Z 90°, 그다음 키는 같은 자세의 반대 부호(짧은 길이면 가운데에서도 90° 그대로)
        const float s = std::sqrt(0.5f);
        Array<ChanSpec> ch;
        ch.pushBack(ChanSpec{ "arm", 1, AnimPath::TRANSLATION, AnimInterp::LINEAR, tm(100, 300), fl(0, 1, 0, 2, 3, 4) });
        ch.pushBack(ChanSpec{ "root", 0, AnimPath::ROTATION, AnimInterp::LINEAR, tm(0, 200, 400), fl(0, 0, 0, 1, 0, 0, s, s, 0, 0, -s, -s) });
        ch.pushBack(ChanSpec{ "hand", 2, AnimPath::SCALE, AnimInterp::STEP, tm(0, 200), fl(1, 1, 1, 2, 2, 2) });
        // 에르미트: 키 0 (기울기 in 0, 값 0, out 10/초), 키 1 (in −10/초, 값 1, out 0), 구간 0.5 초
        ch.pushBack(ChanSpec{ "dup", 3, AnimPath::TRANSLATION, AnimInterp::CUBIC, tm(0, 500000000ull),
                              fl(0, 0, 0, 0, 0, 0, 10, 0, 0, -10, 0, 0, 1, 0, 0, 0, 0, 0) });
        ch.pushBack(ChanSpec{ "nobody", ANIM_FILE_NONE, AnimPath::SCALE, AnimInterp::STEP, tm(0), fl(9, 9, 9) });
        Array<EventSpec> ev;
        const Array<uint8_t> bytes = writeClip(500000000ull, AnimLoop::ONCE, ch, ev);
        AnimClipAsset clip;
        expect(AnimClipAsset::open(bytes.data(), bytes.size(), &clip) == AnimClipAsset::Result::OK, "sample clip open");
        AnimPlayer p;
        p.setRig(&rig);
        p.setClip(&clip);
        expect(p.boundChannels() == 4, "bound 4 (dup 는 번호로, nobody 는 건너뜀)");
        p.time().play();
        p.sample(); p.build();
        const float* T = p.poseTranslation().data();
        const float* R = p.poseRotation().data();
        const float* S = p.poseScale().data();
        expect(near(T[3], 0) && near(T[4], 1) && near(T[5], 0), "before first key = first value");
        expect(near(R[3], 1), "rot t0");
        p.update(200);   // t = 200
        expect(near(T[3], 1) && near(T[4], 2) && near(T[5], 2), "translation lerp mid");
        expect(near(R[2], s) && near(R[3], s), "rot at key");
        expect(near(S[6], 2) && near(S[7], 2), "step at key");
        p.update(100);   // t = 300
        expect(near(T[3], 2) && near(T[4], 3) && near(T[5], 4), "translation at last key");
        // 짧은 길: (0,0,s,s) 와 (0,0,−s,−s) 사이 = 같은 자세
        expect(near(std::fabs(R[2]), s) && near(std::fabs(R[3]), s) && R[2] * R[3] > 0, "nlerp short path");
        p.update(100);   // t = 400
        expect(near(T[3], 2) && near(T[5], 4), "after last key = last value");
        // 에르미트 at t=0.4s: u=0.8
        p.time().seek(400000000ull, false);
        p.sample(); p.build();
        {
            const float u = 0.8f, dt = 0.5f, u2 = u * u, u3 = u2 * u;
            const float want = (u3 - 2 * u2 + u) * dt * 10 + (-2 * u3 + 3 * u2) * 1 + (u3 - u2) * dt * -10;
            expect(near(T[9], want), "hermite");
        }
        // nlerp 가운데(0 → 90° 의 t=100): 정규화한 (0,0,s/2,(1+s)/2)
        p.time().seek(100, false);
        p.sample(); p.build();
        {
            float q[4] = { 0, 0, s * 0.5f, 0.5f + s * 0.5f };
            normalize4(q);
            expect(near(R[2], q[2]) && near(R[3], q[3]), "nlerp mid");
            // 계층: hand 의 모델 위치 = root 회전 · (arm 이동 + hand 이동)
            const float* hm = p.nodeMatrix(2);
            // t=100: arm 이동 = (0,1,0), hand 이동 = (0,0.5,0) → 지역 합 (0,1.5,0) 을 root 회전(Z 축 θ)으로
            const float c2 = q[3] * q[3] - q[2] * q[2], s2 = 2 * q[2] * q[3];   // cos θ, sin θ
            expect(near(hm[3], -s2 * 1.5f) && near(hm[7], c2 * 1.5f) && near(hm[11], 0), "hierarchy model matrix");
        }
    }

    void testEvents() {
        Array<ChanSpec> ch;
        ch.pushBack(ChanSpec{ "arm", 1, AnimPath::TRANSLATION, AnimInterp::LINEAR, tm(0, 1000), fl(0, 0, 0, 1, 1, 1) });
        Array<EventSpec> ev;
        ev.pushBack(EventSpec{ 0, "start" }); ev.pushBack(EventSpec{ 300, "step" }); ev.pushBack(EventSpec{ 300, "step2" });
        ev.pushBack(EventSpec{ 1000, "end" });
        const Array<uint8_t> bytes = writeClip(1000, AnimLoop::REPEAT, ch, ev);
        AnimClipAsset clip;
        expect(AnimClipAsset::open(bytes.data(), bytes.size(), &clip) == AnimClipAsset::Result::OK, "event clip open");
        AnimRig rig; makeRig(&rig);
        const uint64_t dts[] = { 0, 100, 250, 1, 649, 1000, 2500, 7, 333, 5000, 1 };
        const TimelineLoop loops[3] = { TimelineLoop::ONCE, TimelineLoop::REPEAT, TimelineLoop::PINGPONG };
        const int32_t speeds[3] = { TimelinePlayer::SPEED_ONE, -TimelinePlayer::SPEED_ONE, TimelinePlayer::SPEED_ONE * 3 / 2 };
        for (int l = 0; l < 3; ++l) {
            for (int sp = 0; sp < 3; ++sp) {
                // 기준: 같은 사건의 Timeline(이름 id = timelineId)
                TimelineBuilder b(1000, loops[l]);
                b.event(0, timelineId("start")); b.event(300, timelineId("step")); b.event(300, timelineId("step2")); b.event(1000, timelineId("end"));
                Timeline ref;
                expect(b.build(&ref) == TimelineBuilder::Result::OK, "ref build");
                TimelinePlayer rp; rp.setTimeline(&ref); rp.setSpeed(speeds[sp]); rp.play();
                AnimPlayer p; p.setRig(&rig); p.setClip(&clip, AnimLoop(l)); p.time().setSpeed(speeds[sp]); p.time().play();
                bool same = hitsText(rp.hits()) == hitsText(p.time().hits());
                for (uint64_t dt : dts) {
                    rp.update(dt); p.update(dt);
                    same = same && hitsText(rp.hits()) == hitsText(p.time().hits()) && rp.time() == p.time().time()
                        && rp.skippedLoops() == p.time().skippedLoops() && rp.finished() == p.time().finished();
                }
                char what[64]; std::snprintf(what, sizeof(what), "events same as timeline (loop %d speed %d)", l, sp);
                expect(same, what);
            }
        }
    }

    bool sameMatrices(const AnimPlayer& a, const AnimPlayer& b, uint32_t nodes) {
        return std::memcmp(a.nodeMatrix(0), b.nodeMatrix(0), size_t(nodes) * 12 * sizeof(float)) == 0;
    }

    void testOpenClosed() {
        AnimRig rig; makeRig(&rig);
        Array<ChanSpec> ch;
        ch.pushBack(ChanSpec{ "arm", 1, AnimPath::TRANSLATION, AnimInterp::LINEAR, tm(0, 1000), fl(0, 1, 0, 3, 1, 0) });
        ch.pushBack(ChanSpec{ "root", 0, AnimPath::ROTATION, AnimInterp::LINEAR, tm(0, 1000), fl(0, 0, 0, 1, 0, 1, 0, 0) });
        Array<EventSpec> ev;
        const Array<uint8_t> bytes = writeClip(1000, AnimLoop::REPEAT, ch, ev);
        AnimClipAsset clip;
        AnimClipAsset::open(bytes.data(), bytes.size(), &clip);
        AnimPlayer closed, open;
        closed.setRig(&rig); closed.setClip(&clip); closed.time().play();
        open.setRig(&rig); open.setClip(&clip); open.time().play();
        const uint32_t hArm = open.expose(1, AnimAccess::READ_WRITE);
        const uint32_t hHand = open.expose(2, AnimAccess::READ);
        expect(open.expose(2, AnimAccess::READ) == hHand && open.exposedCount() == 2, "expose same node same handle");
        expect(open.expose(99, AnimAccess::READ) == AnimPlayer::NONE, "expose out of rig");
        bool same = true;
        for (int i = 0; i < 7; ++i) { closed.update(137); open.update(137); same = same && sameMatrices(closed, open, rig.nodeCount()); }
        expect(same, "open (no writes) == closed bitwise");
        expect(std::memcmp(open.read(hArm).translation, closed.poseTranslation().data() + 3, 12) == 0, "read = sampled");
        expect(std::memcmp(open.modelMatrix(hHand), closed.nodeMatrix(2), 48) == 0, "attachment matrix");
        AnimJointValue v = open.read(hArm);
        v.translation[0] = 10;
        expect(!open.write(hHand, v), "write on READ refused");
        expect(open.write(hArm, v, AnimPlayer::WRITE_TRANSLATION), "write on READ_WRITE");
        closed.update(50); open.update(50);
        // 덮어쓴 arm: 지역 이동 x = 10 → hand 모델도 따라감, 회전은 샘플 그대로
        expect(near(open.poseTranslation()[3], 10), "override applied");
        expect(std::memcmp(open.poseRotation().data(), closed.poseRotation().data(), 16) == 0, "override mask keeps rotation");
        expect(!near(open.nodeMatrix(2)[3], closed.nodeMatrix(2)[3]) || !near(open.nodeMatrix(2)[7], closed.nodeMatrix(2)[7]), "override reaches child");
        expect(!near(open.read(hArm).translation[0], 10), "read keeps sampled (before write)");
        open.release(hArm);
        closed.update(50); open.update(50);
        expect(sameMatrices(closed, open, rig.nodeCount()), "release == closed");
    }

    void testFollow() {
        AnimRig rig; makeRig(&rig);
        Array<ChanSpec> ch;
        ch.pushBack(ChanSpec{ "arm", 1, AnimPath::TRANSLATION, AnimInterp::LINEAR, tm(0, 1000), fl(0, 0, 0, 1, 2, 3) });
        Array<EventSpec> ev; ev.pushBack(EventSpec{ 500, "mid" });
        const Array<uint8_t> bytes = writeClip(1000, AnimLoop::ONCE, ch, ev);
        AnimClipAsset clip;
        AnimClipAsset::open(bytes.data(), bytes.size(), &clip);
        TimelineBuilder b(3000, TimelineLoop::ONCE);
        b.clip(1000, 2500, timelineId("walk"), &clip.timeline(AnimLoop::ONCE));
        Timeline outer;
        expect(b.build(&outer) == TimelineBuilder::Result::OK, "outer build");
        TimelinePlayer op; op.setTimeline(&outer); op.play();
        AnimPlayer f; f.setRig(&rig); f.setClip(&clip, AnimLoop::ONCE); f.follow(&op, 1);
        AnimPlayer solo; solo.setRig(&rig); solo.setClip(&clip, AnimLoop::ONCE); solo.time().play();
        op.update(500); f.update(500);
        expect(near(f.poseTranslation()[3], 0), "outside sub keeps rest pose");
        op.update(800); f.update(0);   // 바깥 1300 → 안 300
        solo.time().seek(300, false); solo.sample(); solo.build();
        expect(sameMatrices(f, solo, rig.nodeCount()), "follow == solo at inner time");
        op.update(300);   // 1600 → 안 600, 사건 mid 가 바깥 hits 에 instance 1 로
        bool sawMid = false;
        for (const TimelineHit& h : op.hits()) { if (h.kind == TimelineHit::Kind::EVENT && h.instance == 1 && h.id == timelineId("mid")) { sawMid = true; } }
        expect(sawMid, "clip event appears in outer hits");
    }

    // 크로스페이드(spec-58 AN5): 시작 = 이전 클립, 중간 = 따로 돌린 두 재생기를 손으로 섞은 값, 끝 = 새 클립 단독. 사건은 새 클립 것만.
    // 도중에 다시 부르면 섞인 자세가 고정 출발점. 길이 0 = setClip + 재생.
    void blendPose(const AnimPlayer& a, const AnimPlayer& b, float w, uint32_t nodes, float* t, float* r) {
        for (uint32_t i = 0; i < nodes * 3; ++i) { t[i] = a.poseTranslation()[i] * (1 - w) + b.poseTranslation()[i] * w; }
        for (uint32_t n = 0; n < nodes; ++n) {
            const float* qa = a.poseRotation().data() + n * 4;
            const float* qb = b.poseRotation().data() + n * 4;
            const float d = qa[0] * qb[0] + qa[1] * qb[1] + qa[2] * qb[2] + qa[3] * qb[3];
            for (int i = 0; i < 4; ++i) { r[n * 4 + i] = qa[i] * (1 - w) + qb[i] * (d < 0 ? -w : w); }
            normalize4(r + n * 4);
        }
    }
    bool samePose(const AnimPlayer& p, const float* t, const float* r, uint32_t nodes, float eps = 1e-6f) {
        bool ok = true;
        for (uint32_t i = 0; i < nodes * 3; ++i) { ok = ok && near(p.poseTranslation()[i], t[i], eps); }
        for (uint32_t i = 0; i < nodes * 4; ++i) { ok = ok && near(p.poseRotation()[i], r[i], eps); }
        return ok;
    }
    void testCrossFade() {
        AnimRig rig; makeRig(&rig);
        const uint32_t N = rig.nodeCount();
        float qa[4] = { 0, 0, 0.6f, 0.8f }, qb[4] = { 0, 0.6f, 0, -0.8f };   // a·b 의 내적 < 0(짧은 길)
        Array<ChanSpec> ca;
        ca.pushBack(ChanSpec{ "arm", 1, AnimPath::TRANSLATION, AnimInterp::LINEAR, tm(0, 1000), fl(0, 0, 0, 10, 0, 0) });
        ca.pushBack(ChanSpec{ "hand", 2, AnimPath::ROTATION, AnimInterp::LINEAR, tm(0, 1000), fl(0, 0, 0, 1, qa[0], qa[1], qa[2], qa[3]) });
        Array<EventSpec> ea; ea.pushBack(EventSpec{ 500, "a" });
        Array<ChanSpec> cb;
        cb.pushBack(ChanSpec{ "arm", 1, AnimPath::TRANSLATION, AnimInterp::LINEAR, tm(0, 1000), fl(0, 5, 0, 0, 5, 10) });
        cb.pushBack(ChanSpec{ "hand", 2, AnimPath::ROTATION, AnimInterp::LINEAR, tm(0, 1000), fl(qb[0], qb[1], qb[2], qb[3], 0, 0, 0, 1) });
        Array<EventSpec> eb; eb.pushBack(EventSpec{ 150, "b" });
        const Array<uint8_t> ba = writeClip(1000, AnimLoop::REPEAT, ca, ea), bb = writeClip(1000, AnimLoop::REPEAT, cb, eb);
        AnimClipAsset A, B;
        expect(AnimClipAsset::open(ba.data(), ba.size(), &A) == AnimClipAsset::Result::OK && AnimClipAsset::open(bb.data(), bb.size(), &B) == AnimClipAsset::Result::OK, "fade clips open");
        AnimPlayer refA, refB;
        refA.setRig(&rig); refA.setClip(&A); refA.time().play();
        refB.setRig(&rig); refB.setClip(&B); refB.time().play();
        float t[5 * 3], r[5 * 4];

        AnimPlayer p; p.setRig(&rig); p.setClip(&A); p.time().play();
        p.update(300);
        p.crossFade(&B, AnimLoop::REPEAT, 400);
        expect(p.fading() && p.fadingClip() == &A && p.clip() == &B && near(p.fadeWeight(), 0), "fade starts with the old clip as the live layer");
        p.sample();
        refA.update(300);
        blendPose(refA, refB, 0, N, t, r);
        expect(samePose(p, t, r, N), "fade w=0 == old clip");
        p.advance(200);
        bool onlyB = true, sawB = false;
        for (const TimelineHit& h : p.time().hits()) {
            if (h.kind != TimelineHit::Kind::EVENT) { continue; }
            if (h.id == timelineId("b")) { sawB = true; } else { onlyB = false; }
        }
        expect(sawB && onlyB, "during the fade only the new clip's events");
        p.sample();
        refA.update(200); refB.update(200);
        blendPose(refA, refB, 0.5f, N, t, r);
        expect(near(p.fadeWeight(), 0.5f) && samePose(p, t, r, N), "fade mid == hand blend of the two players");
        p.advance(200);
        p.sample();
        refB.update(200);
        blendPose(refB, refB, 1, N, t, r);   // 새 클립 단독(섞기 손셈은 w = 1 에서 짧은 길 부호로 -q 가 될 수 있어 쓰지 않음)
        expect(!p.fading() && !p.fadingClip() && samePose(p, t, r, N), "fade end == new clip alone");

        // 도중에 다시: 고정 출발점
        AnimPlayer q; q.setRig(&rig); q.setClip(&A); q.time().play();
        q.update(300);
        q.crossFade(&B, AnimLoop::REPEAT, 400);
        q.update(100);
        Array<float> heldT = q.poseTranslation().clone(), heldR = q.poseRotation().clone();
        q.crossFade(&A, AnimLoop::REPEAT, 400);
        expect(q.fading() && !q.fadingClip() && q.clip() == &A, "re-fade freezes the blended pose");
        q.sample();
        expect(samePose(q, heldT.data(), heldR.data(), N), "re-fade w=0 == held blend");
        q.advance(200);
        q.sample();
        AnimPlayer ra; ra.setRig(&rig); ra.setClip(&A); ra.time().play(); ra.update(200);
        AnimPlayer held; held.setRig(&rig);   // 섞을 값을 손으로: held 자세 → ra
        for (uint32_t i = 0; i < N * 3; ++i) { t[i] = heldT[i] * 0.5f + ra.poseTranslation()[i] * 0.5f; }
        for (uint32_t n = 0; n < N; ++n) {
            const float* x = heldR.data() + n * 4;
            const float* y = ra.poseRotation().data() + n * 4;
            const float d = x[0] * y[0] + x[1] * y[1] + x[2] * y[2] + x[3] * y[3];
            for (int i = 0; i < 4; ++i) { r[n * 4 + i] = x[i] * 0.5f + y[i] * (d < 0 ? -0.5f : 0.5f); }
            normalize4(r + n * 4);
        }
        expect(samePose(q, t, r, N), "re-fade mid == held pose blended with the new clip");

        // 길이 0: setClip + 재생(섞지 않음), 속도는 그대로
        AnimPlayer z; z.setRig(&rig); z.setClip(&A); z.time().setSpeed(2 * TimelinePlayer::SPEED_ONE); z.time().play();
        z.update(100);
        z.crossFade(&B, AnimLoop::REPEAT, 0);
        z.update(100);
        AnimPlayer rb; rb.setRig(&rig); rb.setClip(&B); rb.time().play(); rb.update(200);
        blendPose(rb, rb, 1, N, t, r);
        expect(!z.fading() && z.time().speed() == 2 * TimelinePlayer::SPEED_ONE && samePose(z, t, r, N), "duration 0 == setClip + play at the same speed");
        // setClip 은 섞기를 끊음
        z.crossFade(&A, AnimLoop::REPEAT, 1000);
        z.setClip(&B);
        expect(!z.fading() && !z.fadingClip(), "setClip cancels the fade");
    }

    void testRestBuild() {
        // setRig 가 쉼 자세로 행렬을 지음(클립 없이도 붙임점·관절 행렬을 읽을 수 있음)
        AnimRig rig; makeRig(&rig);
        AnimPlayer p; p.setRig(&rig);
        expect(near(p.nodeMatrix(2)[7], 1.5f) && near(p.nodeMatrix(2)[0], 1.0f), "rest build at setRig");
    }

    // ---------------------------------------------------------------- glTF 샘플
    bool readFile(const char* path, Array<uint8_t>* out) {
        FILE* f = std::fopen(path, "rb");
        if (!f) { return false; }
        std::fseek(f, 0, SEEK_END); const long n = std::ftell(f); std::fseek(f, 0, SEEK_SET);
        out->resize(size_t(n));
        const size_t r = std::fread(out->data(), 1, size_t(n), f);
        std::fclose(f);
        return r == size_t(n);
    }

    /// 스킨 경계(모델 v3, 앱 요청 E39): 클립을 굽기와 어긋난 촘촘한 시각(601)으로 재생하며 원본 정점을 CPU 로 스킨해 노드 지역에서 구운
    /// 상자 안인지 봄. 상자가 헐거운 정도(실제로 지난 자리의 가장 긴 변 대비)와 메시 경계만으로는 벗어났을 표본 수도 찍음.
    void checkSkinBounds(const char* name, const cgltf_data* data, const ModelAsset& model, const Array<AnimClipAsset>& clips, bool leavesMesh) {
        const cgltf_node* src = nullptr;
        uint32_t node = MODEL_FILE_NONE, skinned = 0;
        for (size_t i = 0; i < data->nodes_count; ++i) { if (data->nodes[i].skin && data->nodes[i].mesh) { src = &data->nodes[i]; ++skinned; } }
        for (uint32_t i = 0; i < model.nodeCount(); ++i) { if (model.node(i).skin != MODEL_FILE_NONE) { node = i; } }
        char what[200];
        std::snprintf(what, sizeof(what), "%s skin bounds: one skinned node", name);
        expect(skinned == 1 && node != MODEL_FILE_NONE, what);
        if (skinned != 1 || node == MODEL_FILE_NONE) { return; }
        const ModelNode& mn = model.node(node);
        AnimRig rig;
        if (!AnimRig::fromModel(model, &rig)) { ++failures; return; }
        struct Vertex { float p[3], w[4]; uint32_t j[4]; };
        Array<Vertex> verts;
        float meshLo[3] = { 1e30f, 1e30f, 1e30f }, meshHi[3] = { -1e30f, -1e30f, -1e30f };
        for (size_t pi = 0; pi < src->mesh->primitives_count; ++pi) {
            const cgltf_primitive& prim = src->mesh->primitives[pi];
            const cgltf_accessor *pos = nullptr, *jnt = nullptr, *wgt = nullptr;
            for (size_t a = 0; a < prim.attributes_count; ++a) {
                if (prim.attributes[a].type == cgltf_attribute_type_position) { pos = prim.attributes[a].data; }
                if (prim.attributes[a].type == cgltf_attribute_type_joints && prim.attributes[a].index == 0) { jnt = prim.attributes[a].data; }
                if (prim.attributes[a].type == cgltf_attribute_type_weights && prim.attributes[a].index == 0) { wgt = prim.attributes[a].data; }
            }
            if (!pos || !jnt || !wgt) { ++failures; std::printf("FAIL %s attributes\n", name); return; }
            for (size_t v = 0; v < pos->count; ++v) {
                Vertex x;
                cgltf_uint j[4] = { 0, 0, 0, 0 };
                cgltf_accessor_read_float(pos, v, x.p, 3);
                cgltf_accessor_read_float(wgt, v, x.w, 4);
                cgltf_accessor_read_uint(jnt, v, j, 4);
                x.p[2] = -x.p[2];
                const float sum = x.w[0] + x.w[1] + x.w[2] + x.w[3];
                for (int k = 0; k < 4; ++k) { x.w[k] /= sum; x.j[k] = j[k]; }
                for (int k = 0; k < 3; ++k) { meshLo[k] = std::fmin(meshLo[k], x.p[k]); meshHi[k] = std::fmax(meshHi[k], x.p[k]); }
                verts.pushBack(x);
            }
        }
        uint64_t samples = 0, outside = 0, outsideMesh = 0;
        float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
        for (const AnimClipAsset& clip : clips) {
            AnimPlayer p; p.setRig(&rig); p.setClip(&clip, AnimLoop::ONCE); p.time().play();
            for (int s = 0; s <= 601; ++s) {
                if (s) { p.update(clip.length() / 601 + 1); }
                const float* m = p.nodeMatrix(node);
                const float* pal = p.skinMatrices(mn.skin);
                const float det = m[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (m[4] * m[10] - m[6] * m[8]) + m[2] * (m[4] * m[9] - m[5] * m[8]);
                for (const Vertex& v : verts) {
                    float w[3] = { 0, 0, 0 };
                    for (int k = 0; k < 4; ++k) {
                        const float* b = pal + size_t(v.j[k]) * 12;
                        for (int r = 0; r < 3; ++r) { w[r] += v.w[k] * (b[r * 4] * v.p[0] + b[r * 4 + 1] * v.p[1] + b[r * 4 + 2] * v.p[2] + b[r * 4 + 3]); }
                    }
                    // 노드 지역으로(크래머)
                    const float d[3] = { w[0] - m[3], w[1] - m[7], w[2] - m[11] };
                    const float q[3] = {
                        (d[0] * (m[5] * m[10] - m[6] * m[9]) - m[1] * (d[1] * m[10] - m[6] * d[2]) + m[2] * (d[1] * m[9] - m[5] * d[2])) / det,
                        (m[0] * (d[1] * m[10] - m[6] * d[2]) - d[0] * (m[4] * m[10] - m[6] * m[8]) + m[2] * (m[4] * d[2] - d[1] * m[8])) / det,
                        (m[0] * (m[5] * d[2] - d[1] * m[9]) - m[1] * (m[4] * d[2] - d[1] * m[8]) + d[0] * (m[4] * m[9] - m[5] * m[8])) / det };
                    bool in = true, inMesh = true;
                    for (int k = 0; k < 3; ++k) {
                        in = in && q[k] >= mn.skinBoundsMin[k] && q[k] <= mn.skinBoundsMax[k];
                        inMesh = inMesh && q[k] >= meshLo[k] - 1e-4f && q[k] <= meshHi[k] + 1e-4f;
                        lo[k] = std::fmin(lo[k], q[k]); hi[k] = std::fmax(hi[k], q[k]);
                    }
                    ++samples; outside += !in; outsideMesh += !inMesh;
                }
            }
        }
        const float real = std::fmax(hi[0] - lo[0], std::fmax(hi[1] - lo[1], hi[2] - lo[2]));
        float loose = 0.0f;   // 여섯 면 중 가장 헐거운 틈
        for (int k = 0; k < 3; ++k) { loose = std::fmax(loose, std::fmax(lo[k] - mn.skinBoundsMin[k], mn.skinBoundsMax[k] - hi[k])); }
        std::printf("  %s: skin bounds [%.3f %.3f %.3f]..[%.3f %.3f %.3f], real [%.3f %.3f %.3f]..[%.3f %.3f %.3f], loosest face %.1f%% of the longest edge, "
                    "vertex samples %llu, outside %llu (mesh bounds alone: %llu)\n", name,
                    double(mn.skinBoundsMin[0]), double(mn.skinBoundsMin[1]), double(mn.skinBoundsMin[2]),
                    double(mn.skinBoundsMax[0]), double(mn.skinBoundsMax[1]), double(mn.skinBoundsMax[2]),
                    double(lo[0]), double(lo[1]), double(lo[2]), double(hi[0]), double(hi[1]), double(hi[2]), double(100.0f * loose / real),
                    (unsigned long long)samples, (unsigned long long)outside, (unsigned long long)outsideMesh);
        std::snprintf(what, sizeof(what), "%s skin bounds hold every sampled vertex", name);
        expect(samples > 0 && outside == 0, what);
        std::snprintf(what, sizeof(what), "%s leaves the mesh bounds", name);
        expect(!leavesMesh || outsideMesh > 0, what);
    }

    /// 코드로 지은 .glb(뿌리 관절이 10 m 움직임)와, 스킨 경계가 뒤집힌 모델의 거절.
    void testSkinMover() {
        const Array<uint8_t> bytes = skinMoverGlb();
        GltfBakeProfile prof;
        prof.vertex.pushBack(GltfVertexElement{ uint32_t(VertexSemantic::POSITION), 0, 3, false });
        GltfBakeOptions o;
        o.profile = &prof; o.path = "mover"; o.name = "mover";
        GltfBakeResult res;
        if (!bakeGltf(bytes.data(), bytes.size(), o, &res)) { std::printf("FAIL bake mover: %s\n", res.error.cStr()); ++failures; return; }
        ModelAsset model;
        Array<AnimClipAsset> clips;
        for (GltfBakeFile& f : res.files) {
            if (f.kind == GltfBakeKind::ANIM_CLIP) {
                AnimClipAsset c;
                expect(AnimClipAsset::open(f.bytes.data(), f.bytes.size(), &c) == AnimClipAsset::Result::OK, "mover clip");
                clips.pushBack(static_cast<AnimClipAsset&&>(c));
            }
            if (f.kind == GltfBakeKind::MODEL) {
                expect(ModelAsset::open(f.bytes.data(), f.bytes.size(), &model) == ModelAsset::Result::OK, "mover model");
                ModelFileHeader h;
                std::memcpy(&h, f.bytes.data(), sizeof(h));
                const size_t at = sizeof(h) + h.meshCount * sizeof(ModelFileMesh) + h.slotCount * sizeof(ModelFileSlot) + sizeof(ModelFileNode);   // 노드 1
                ModelFileNode n;
                std::memcpy(&n, f.bytes.data() + at, sizeof(n));
                n.skinBoundsMin[0] = n.skinBoundsMax[0] + 1.0f;
                std::memcpy(f.bytes.data() + at, &n, sizeof(n));
                ModelAsset broken;
                expect(ModelAsset::open(f.bytes.data(), f.bytes.size(), &broken) == ModelAsset::Result::CORRUPT, "inverted skin bounds rejected");
            }
        }
        cgltf_options co{};
        cgltf_data* data = nullptr;
        if (cgltf_parse(&co, bytes.data(), bytes.size(), &data) != cgltf_result_success || cgltf_load_buffers(&co, data, "") != cgltf_result_success) {
            std::printf("FAIL cgltf mover\n"); ++failures; return;
        }
        checkSkinBounds("mover", data, model, clips, true);
        cgltf_free(data);
    }

    /// 클립의 원래 이름(앱 요청 E40): 한글·이스케이프(\\u, 서로게이트 쌍)·이름 없음. 구운 이름은 그대로.
    void testClipSourceName() {
        struct Case { const char* json; const char* source; const char* baked; };
        const Case cases[] = {
            { "\"name\":\"Run Fast\",", "Run Fast", "0_run_fast" },
            { "\"name\":\"\xEA\xB1\xB7\xEA\xB8\xB0\",", "\xEA\xB1\xB7\xEA\xB8\xB0", nullptr },                      // 걷기(UTF-8)
            { "\"name\":\"\\uAC77\\uAE30 \\\"A\\\" \\uD83D\\uDE00\",", "\xEA\xB1\xB7\xEA\xB8\xB0 \"A\" \xF0\x9F\x98\x80", nullptr },
            { "", "", "0" },
        };
        for (const Case& k : cases) {
            const Array<uint8_t> bytes = skinMoverGlb(k.json);
            GltfBakeProfile prof;
            prof.vertex.pushBack(GltfVertexElement{ uint32_t(VertexSemantic::POSITION), 0, 3, false });
            GltfBakeOptions o;
            o.profile = &prof; o.path = "mover"; o.name = "mover";
            GltfBakeResult res;
            if (!bakeGltf(bytes.data(), bytes.size(), o, &res)) { std::printf("FAIL bake clip name: %s\n", res.error.cStr()); ++failures; continue; }
            uint32_t clips = 0;
            for (const GltfBakeFile& f : res.files) {
                if (f.kind != GltfBakeKind::ANIM_CLIP) { expect(f.sourceName.empty(), "source name only on clips"); continue; }
                ++clips;
                expect(f.sourceName == k.source, k.source);
                AnimClipAsset c;
                expect(AnimClipAsset::open(f.bytes.data(), f.bytes.size(), &c) == AnimClipAsset::Result::OK, "clip name open");
                if (k.baked) { expect(c.name() == k.baked, "baked clip name unchanged"); }
            }
            expect(clips == 1, "clip name: one clip");
        }
    }

    void testGltf(const char* root, const char* name) {
        char path[512]; std::snprintf(path, sizeof(path), "%s/tests/gpu/models/%s.glb", root, name);
        Array<uint8_t> bytes;
        if (!readFile(path, &bytes)) { std::printf("FAIL read %s\n", path); ++failures; return; }
        GltfBakeProfile prof;
        prof.vertex.pushBack(GltfVertexElement{ uint32_t(VertexSemantic::POSITION), 0, 3, false });
        prof.vertex.pushBack(GltfVertexElement{ uint32_t(VertexSemantic::JOINTS0), 5, 4, false });
        prof.vertex.pushBack(GltfVertexElement{ uint32_t(VertexSemantic::WEIGHTS0), 0, 4, false });
        GltfBakeOptions o;
        o.profile = &prof; o.path = StringView(name, std::strlen(name)); o.name = o.path;
        GltfBakeResult res;
        if (!bakeGltf(bytes.data(), bytes.size(), o, &res)) { std::printf("FAIL bake %s: %s\n", name, res.error.cStr()); ++failures; return; }
        const GltfBakeFile* modelFile = nullptr;
        Array<const GltfBakeFile*> clips;
        for (const GltfBakeFile& f : res.files) {
            if (f.kind == GltfBakeKind::MODEL) { modelFile = &f; }
            if (f.kind == GltfBakeKind::ANIM_CLIP) { clips.pushBack(&f); }
        }
        ModelAsset model;
        if (!modelFile || ModelAsset::open(modelFile->bytes.data(), modelFile->bytes.size(), &model) != ModelAsset::Result::OK) {
            std::printf("FAIL model %s\n", name); ++failures; return;
        }
        // 원본(cgltf)과 대조
        cgltf_options co{};
        cgltf_data* data = nullptr;
        if (cgltf_parse(&co, bytes.data(), bytes.size(), &data) != cgltf_result_success || cgltf_load_buffers(&co, data, path) != cgltf_result_success) {
            std::printf("FAIL cgltf %s\n", name); ++failures; return;
        }
        char what[160];
        std::snprintf(what, sizeof(what), "%s skins %u == %zu, clips %zu == %zu", name, model.skinCount(), size_t(data->skins_count), clips.size(), size_t(data->animations_count));
        expect(model.skinCount() == data->skins_count && clips.size() == data->animations_count, what);
        for (uint32_t s = 0; s < model.skinCount() && s < data->skins_count; ++s) {
            const ModelSkin& ms = model.skin(s);
            const cgltf_skin& sk = data->skins[s];
            bool ok = ms.joints.size() == sk.joints_count;
            for (size_t j = 0; ok && j < sk.joints_count; ++j) {
                const char* jn = sk.joints[j]->name ? sk.joints[j]->name : "";
                ok = model.node(ms.joints[j]).name == StringView(jn, std::strlen(jn));
                float m[16];
                cgltf_accessor_read_float(sk.inverse_bind_matrices, j, m, 16);
                // 행 우선 R[r][c] = m[c*4+r] · s_r · s_c(Z 뒤집기)
                for (int r = 0; ok && r < 4; ++r) {
                    for (int c = 0; ok && c < 4; ++c) {
                        const float sg = ((r == 2) != (c == 2)) ? -1.0f : 1.0f;
                        ok = ms.inverseBinds[j * 16 + size_t(r) * 4 + size_t(c)] == m[c * 4 + r] * sg;
                    }
                }
            }
            std::snprintf(what, sizeof(what), "%s skin %u joints·inverse binds", name, s);
            expect(ok, what);
        }
        // 스킨 메시 노드는 골격 번호를 가짐
        uint32_t skinnedNodes = 0;
        for (uint32_t i = 0; i < model.nodeCount(); ++i) { if (model.node(i).skin != MODEL_FILE_NONE) { ++skinnedNodes; } }
        size_t srcSkinned = 0;
        for (size_t i = 0; i < data->nodes_count; ++i) { if (data->nodes[i].skin && data->nodes[i].mesh) { ++srcSkinned; } }
        std::snprintf(what, sizeof(what), "%s skinned nodes %u == %zu", name, skinnedNodes, srcSkinned);
        expect(skinnedNodes == srcSkinned, what);
        AnimRig rig;
        std::snprintf(what, sizeof(what), "%s rig from model", name);
        expect(AnimRig::fromModel(model, &rig), what);
        Array<AnimClipAsset> opened;
        for (size_t a = 0; a < clips.size() && a < data->animations_count; ++a) {
            AnimClipAsset clip;
            const AnimClipAsset::Result r = AnimClipAsset::open(clips[a]->bytes.data(), clips[a]->bytes.size(), &clip);
            std::snprintf(what, sizeof(what), "%s clip %zu open (%u)", name, a, uint32_t(r));
            expect(r == AnimClipAsset::Result::OK, what);
            if (r != AnimClipAsset::Result::OK) { continue; }
            const cgltf_animation& an = data->animations[a];
            size_t trs = 0;
            uint64_t maxNs = 0;
            bool keysOk = true;
            for (size_t c = 0; c < an.channels_count; ++c) {
                const cgltf_animation_channel& sc = an.channels[c];
                if (sc.target_path == cgltf_animation_path_type_weights) { continue; }
                if (trs >= clip.channels().size()) { keysOk = false; break; }
                const AnimChannel& dc = clip.channels()[trs++];
                keysOk = keysOk && dc.keyCount == sc.sampler->input->count;
                for (uint32_t k = 0; keysOk && k < dc.keyCount; ++k) {
                    float ts; cgltf_accessor_read_float(sc.sampler->input, k, &ts, 1);
                    const uint64_t ns = uint64_t(std::llround(double(ts) * 1e9));
                    keysOk = clip.times()[dc.firstTime + k] == ns;
                    if (ns > maxNs) { maxNs = ns; }
                }
                // 첫 값의 좌표 바꿈
                float v[4] = { 0, 0, 0, 0 };
                const size_t vi = sc.sampler->interpolation == cgltf_interpolation_type_cubic_spline ? 1 : 0;
                cgltf_accessor_read_float(sc.sampler->output, vi, v, dc.path == AnimPath::ROTATION ? 4 : 3);
                const float* got = clip.values().data() + dc.firstValue + (vi ? (dc.path == AnimPath::ROTATION ? 4 : 3) : 0);
                if (dc.path == AnimPath::TRANSLATION) { keysOk = keysOk && got[0] == v[0] && got[1] == v[1] && got[2] == -v[2]; }
                else if (dc.path == AnimPath::ROTATION) { keysOk = keysOk && got[0] == -v[0] && got[1] == -v[1] && got[2] == v[2] && got[3] == v[3]; }
                else { keysOk = keysOk && got[0] == v[0] && got[1] == v[1] && got[2] == v[2]; }
                const char* tn = sc.target_node->name ? sc.target_node->name : "";
                keysOk = keysOk && dc.targetId == animNameId(tn, uint32_t(std::strlen(tn))) && model.node(dc.targetNode).name == StringView(tn, std::strlen(tn));
            }
            std::snprintf(what, sizeof(what), "%s clip %zu channels·keys·values·targets (%zu)", name, a, trs);
            expect(keysOk && trs == clip.channels().size() && clip.length() == (maxNs ? maxNs : 1), what);
            AnimPlayer p; p.setRig(&rig); p.setClip(&clip);
            std::snprintf(what, sizeof(what), "%s clip %zu all channels bound (%u/%zu)", name, a, p.boundChannels(), clip.channels().size());
            expect(p.boundChannels() == clip.channels().size(), what);
            p.time().play();
            bool finite = true;
            for (int i = 0; i < 20; ++i) {
                p.update(clip.length() / 13 + 1);
                for (uint32_t s = 0; s < rig.skinCount(); ++s) {
                    for (size_t j = 0; j < rig.skin(s).joints.size() * 12; ++j) { finite = finite && std::isfinite(p.skinMatrices(s)[j]); }
                }
            }
            std::snprintf(what, sizeof(what), "%s clip %zu palette finite", name, a);
            expect(finite, what);
            p.setClip(nullptr);
            opened.pushBack(static_cast<AnimClipAsset&&>(clip));
        }
        checkSkinBounds(name, data, model, opened, false);
        // 쉼 자세(클립 없음)에서 관절 행렬 = 관절 모델 · 역바인드 — 바인드 자세 모델이면 항등에 가까움(CesiumMan·Fox·RiggedSimple 은 쉼 = 바인드)
        AnimPlayer rest; rest.setRig(&rig);
        float worst = 0.0f;
        for (uint32_t s = 0; s < rig.skinCount(); ++s) {
            const float* pm = rest.skinMatrices(s);
            for (size_t j = 0; j < rig.skin(s).joints.size(); ++j) {
                for (int r = 0; r < 3; ++r) { for (int c = 0; c < 4; ++c) { const float want = r == c ? 1.0f : 0.0f; worst = std::fmax(worst, std::fabs(pm[j * 12 + size_t(r) * 4 + size_t(c)] - want)); } }
            }
        }
        std::printf("  %s: nodes %u, skins %u, clips %zu, rest palette |M - I| max %.3g\n", name, model.nodeCount(), model.skinCount(), clips.size(), double(worst));
        cgltf_free(data);
    }
}

int main(int argc, char** argv) {
    const char* root = argc > 1 ? argv[1] : ".";
    testOpenReject();
    testSample();
    testEvents();
    testOpenClosed();
    testFollow();
    testCrossFade();
    testRestBuild();
    testSkinMover();
    testClipSourceName();
    testGltf(root, "RiggedSimple");
    testGltf(root, "CesiumMan");
    testGltf(root, "Fox");
    if (failures) { std::printf("anim: %d failure(s)\n", failures); return 1; }
    std::printf("anim: OK\n");
    return 0;
}
