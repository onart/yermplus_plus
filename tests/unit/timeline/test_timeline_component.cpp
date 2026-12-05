// 타임라인 컴포넌트(spec-41 TL2, src/scene/yr_timeline.cpp TimelineComponent) 단위 시험. ECS Manager 로 돌림, GPU 없음.
// 본 것: bind 거절(타임라인 없음·slot 없음·성분 수 다름), Manager 가 준 dt 로 재생하고 칸에 씀(float·2·4 성분), 하위 클립 밖이면 칸을
// 그대로 둠, 같은 칸은 묶은 순서대로 덮어씀, 대상이 떨어지면 건너뜀, unbindAll, 엔티티 없이 apply.
#include "../../../src/scene/yr_timeline.h"
#include "../../../src/core/yr_generic_update.h"
#include "../../../src/core/yr_update.h"

#include <cstdint>
#include <cstdio>

using namespace yr;

namespace {
    int failures = 0;

    void expect(bool ok, const char* what) {
        if (!ok) { std::printf("FAIL %s\n", what); ++failures; }
    }

    bool near(float a, float b) { return a - b < 1e-4f && b - a < 1e-4f; }

    struct F2 { float x, y; };
    struct F4 { float r, g, b, a; };

    struct Target {
        float alpha = -1.0f;
        float beta = -1.0f;
        F2 pos{ -1.0f, -1.0f };
        F4 color{ -1.0f, -1.0f, -1.0f, -1.0f };
    };

    void tick(int ms) { Updator::update(Duration::ms(ms)); }

    void reap() { for (int i = 0; i < 3; ++i) { tick(1); } }

    /// 성분 둘·트랙 둘인 하위(slotTrack 시험용).
    const Timeline& tl0Child() {
        static Timeline t;
        if (t.length() == 0) {
            TimelineBuilder b(10, TimelineLoop::ONCE);
            const float v[2] = {0, 0};
            b.key(b.track(0, 2), 0, v, TimelineInterp::STEP);
            b.key(b.track(1, 2), 0, v, TimelineInterp::STEP);
            b.build(&t);
        }
        return t;
    }
}

int main() {
    const uint64_t S = 1000000000ull;
    // 하위: 색 계단(0 초 → 빨강, 0.2 초 → 파랑).
    TimelineBuilder cb(S, TimelineLoop::ONCE);
    const uint32_t ct = cb.track(1, 4);
    const float red[4] = {1, 0, 0, 1}, blue[4] = {0, 0, 1, 1};
    cb.key(ct, 0, red, TimelineInterp::STEP);
    cb.key(ct, S / 5, blue, TimelineInterp::STEP);
    Timeline child;
    expect(cb.build(&child) == TimelineBuilder::Result::OK, "child build");

    TimelineBuilder b(S, TimelineLoop::ONCE);
    const uint32_t ta = b.track(10, 1);
    const uint32_t tp = b.track(11, 2);
    const uint32_t tk = b.track(12, 1);
    const float z1[1] = {0}, o1[1] = {1}, z2[2] = {0, 0}, p2[2] = {10, 20}, five[1] = {5};
    b.key(ta, 0, z1, TimelineInterp::LINEAR);
    b.key(ta, S, o1, TimelineInterp::LINEAR);
    b.key(tp, 0, z2, TimelineInterp::LINEAR);
    b.key(tp, S, p2, TimelineInterp::LINEAR);
    b.key(tk, 0, five, TimelineInterp::STEP);
    b.clip(S / 2, S, 1, &child);
    Timeline tl;
    expect(b.build(&tl) == TimelineBuilder::Result::OK, "build");
    {
        // 하위 둘: 앞 하위의 끝 바로 다음 slot 은 뒤 하위의 첫 트랙.
        TimelineBuilder twin(S, TimelineLoop::ONCE);
        twin.clip(0, S / 2, 1, &child);
        twin.clip(S / 2, S, 2, &tl0Child());
        Timeline two;
        expect(twin.build(&two) == TimelineBuilder::Result::OK, "two build");
        expect(two.slotTrack(0) == &child.tracks()[0] && two.slotTrack(1) == &tl0Child().tracks()[0] && two.slotTrack(3) == nullptr, "slotTrack 하위 둘");
    }
    expect(tl.slotCount() == 4 && tl.slotTrack(3) == &child.tracks()[0] && tl.slotTrack(1) == &tl.tracks()[1] && tl.slotTrack(4) == nullptr, "slotTrack");

    {
        Entity e;
        auto target = e.addComponent<Target, NEVER>();
        auto tc = e.addComponent<TimelineComponent>();
        expect(!tc->bind<&Target::alpha>(0, target), "타임라인 없으면 거절");
        tc->player.setTimeline(&tl);
        expect(!tc->bind<&Target::pos>(0, target), "성분 수 다르면 거절");
        expect(!tc->bind<&Target::alpha>(9, target), "없는 slot 거절");
        expect(tc->bind<&Target::alpha>(0, target), "alpha 묶음");
        expect(tc->bind<&Target::pos>(1, target), "pos 묶음");
        expect(tc->bind<&Target::color>(3, target), "color 묶음(하위 트랙)");
        expect(tc->bind<&Target::beta>(0, target) && tc->bind<&Target::beta>(2, target), "beta 둘(뒤가 이김)");
        expect(tc->bindingCount() == 5, "묶기 수");
        tc->player.play();
        tc->apply();
        expect(near(target->alpha, 0) && near(target->pos.x, 0) && near(target->pos.y, 0), "play 뒤 apply");
        expect(near(target->color.r, -1), "하위 밖이면 칸 그대로");
        expect(near(target->beta, 5), "같은 칸은 묶은 순서대로 덮어씀");
        tick(100);
        tick(100);
        expect(near(target->alpha, 0.2f) && near(target->pos.x, 2) && near(target->pos.y, 4), "Manager dt 로 재생·씀");
        for (int i = 0; i < 4; ++i) { tick(100); }
        expect(near(target->alpha, 0.6f) && near(target->color.r, 1) && near(target->color.b, 0), "하위 안(빨강)");
        tick(100);
        tick(100);
        expect(near(target->color.r, 0) && near(target->color.b, 1), "하위 0.3 초(파랑)");
        target->alpha = -7.0f;
        tc->unbindAll();
        tick(100);
        expect(near(target->alpha, -7.0f) && tc->bindingCount() == 0, "unbindAll");

        // 대상이 떨어지면 건너뜀.
        Entity other;
        auto t2 = other.addComponent<Target, NEVER>();
        expect(tc->bind<&Target::alpha>(0, t2), "other 묶음");
        other.destroy();
        reap();
        expect(!t2, "other 떨어짐");
        tick(50);
        expect(tc->player.time() > 0, "떨어진 대상 건너뛰고 계속");
        e.destroy();
        reap();
    }

    {
        // 엔티티 없이: player 를 앱이 진행하고 apply.
        Entity e;
        auto target = e.addComponent<Target, NEVER>();
        TimelineComponent tc;
        tc.player.setTimeline(&tl);
        expect(tc.bind<&Target::alpha>(0, target), "엔티티 없이 묶음");
        tc.player.play();
        tc.player.seek(S / 4, false);
        tc.apply();
        expect(near(target->alpha, 0.25f), "엔티티 없이 seek·apply");
        e.destroy();
        reap();
    }

    if (failures == 0) { std::printf("timeline component: all passed\n"); }
    return failures == 0 ? 0 : 1;
}
