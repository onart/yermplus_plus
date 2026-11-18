// Deque(yr_deque.h, RING·CHUNKED 두 판)·DeepCopyDeque 시험 — 거울은 std::deque<int>.

#include "test_common.h"

#include <deque>
#include <type_traits>

#include "../../../src/core/yr_deque.h"

using namespace yr;

namespace {

    template<class T> T mk(int x) { return T(x); }

    template<class D>
    bool same(const D& d, const std::deque<int>& r) {
        if (d.size() != r.size() || d.empty() != r.empty()) { return false; }
        for (size_t i = 0; i < r.size(); ++i) {
            if (valOf(d[i]) != r[i]) { return false; }
        }
        if (!r.empty() && (valOf(d.front()) != r.front() || valOf(d.back()) != r.back())) { return false; }
        size_t i = 0;
        for (auto it = d.begin(); it != d.end(); ++it, ++i) {
            if (i >= r.size() || valOf(*it) != r[i]) { return false; }
        }
        return i == r.size();
    }

    template<class D, class T>
    void dequeRandom(uint64_t seed, int steps) {
        constexpr bool TR = std::is_same_v<T, Tracked>;
        D d, b;
        std::deque<int> r, rb;
        Rng rng(seed);
        for (int s = 0; s < steps; ++s) {
            // 앞쪽 넣기·빼기 비율을 구간마다 바꿔 크기가 오르내리게 함
            const bool grow = ((s / 2000) & 1) == 0;
            const uint32_t op = rng.below(16);
            const int x = int(rng.below(1000));
            const size_t n = r.size();
            switch (op) {
            case 0: {
                const T t = mk<T>(x);
                d.pushBack(t);
                r.push_back(x);
                break;
            }
            case 1: d.pushBack(mk<T>(x)); r.push_back(x); break;
            case 2: CHECK_STEP(s, op, valOf(d.emplaceBack(x)) == x); r.push_back(x); break;
            case 3: {
                const T t = mk<T>(x);
                d.pushFront(t);
                r.push_front(x);
                break;
            }
            case 4: d.pushFront(mk<T>(x)); r.push_front(x); break;
            case 5: CHECK_STEP(s, op, valOf(d.emplaceFront(x)) == x); r.push_front(x); break;
            case 6:
            case 7:
                if (n && (!grow || rng.below(3) == 0)) {
                    d.popFront();
                    r.pop_front();
                }
                break;
            case 8:
            case 9:
                if (n && (!grow || rng.below(3) == 0)) {
                    d.popBack();
                    r.pop_back();
                }
                break;
            case 10:
                if (n) {
                    const size_t i = rng.below(uint32_t(n));
                    auto next = d.erase(typename D::Iterator(&d, uint32_t(i)));
                    CHECK_STEP(s, op, next.index() == i);
                    r.erase(r.begin() + ptrdiff_t(i));
                }
                break;
            case 11:
                if (rng.below(40) == 0) {
                    d.clear();
                    r.clear();
                    CHECK_STEP(s, op, d.empty() && d.begin() == d.end());
                }
                break;
            case 12: {
                D c = d.clone();
                CHECK_STEP(s, op, same(c, r));
                D m(static_cast<D&&>(c));
                CHECK_STEP(s, op, c.empty());
                d = static_cast<D&&>(m);
                CHECK_STEP(s, op, m.empty());
                break;
            }
            case 13:
                d.swap(b);
                r.swap(rb);
                break;
            case 14:
                // 자기 원소 넣기(링은 자라면 옮겨짐)
                if (n) {
                    const size_t i = rng.below(uint32_t(n));
                    if (rng.below(2)) {
                        d.pushBack(d[i]);
                        r.push_back(r[i]);
                    }
                    else {
                        d.pushFront(d[i]);
                        r.push_front(r[i]);
                    }
                }
                break;
            case 15:
                if (n) {
                    const size_t i = rng.below(uint32_t(n));
                    d[i] = mk<T>(x);
                    r[i] = x;
                }
                break;
            default: break;
            }
            CHECK_STEP(s, op, d.size() == r.size() && b.size() == rb.size());
            if ((s & 7) == 0 || n < 20) { CHECK_STEP(s, op, same(d, r) && same(b, rb)); }
            CHECK_STEP(s, op, g_live == (TR ? long(r.size() + rb.size()) : 0));
        }
        CHECK(same(d, r) && same(b, rb));
    }

    void edges() {
        // 빈 줄
        {
            Deque<Tracked> e;
            CHECK(e.empty() && e.size() == 0 && e.begin() == e.end());
            e.clear();
            Deque<Tracked> c = e.clone();
            CHECK(c.empty());
            Deque<Tracked, DequeLayout::CHUNKED> ec;
            CHECK(ec.empty() && ec.begin() == ec.end());
            ec.clear();
        }
        // 원소 하나(앞으로 넣고 뒤로 빼기, 그 반대)
        {
            Deque<Tracked> one;
            one.pushFront(Tracked(1));
            CHECK(one.size() == 1 && one.front().v == 1 && one.back().v == 1 && g_live == 1);
            one.popBack();
            CHECK(one.empty() && g_live == 0);
            Deque<Tracked, DequeLayout::CHUNKED> oc;
            oc.pushBack(Tracked(2));
            oc.popFront();
            CHECK(oc.empty() && g_live == 0);
            oc.pushFront(Tracked(3));
            CHECK(oc.size() == 1 && oc[0].v == 3);
        }
        CHECK(g_live == 0);
        // CHUNKED: 양끝에 넣고 빼도 다른 원소 자리는 그대로
        {
            Deque<Tracked, DequeLayout::CHUNKED> d;
            for (int i = 0; i < 10; ++i) { d.emplaceBack(i); }
            Tracked* p = &d[5];
            for (int i = 0; i < 1000; ++i) {
                d.emplaceFront(-i);
                d.emplaceBack(i + 100);
            }
            CHECK(&d[1005] == p && p->v == 5);
            for (int i = 0; i < 900; ++i) {
                d.popFront();
                d.popBack();
            }
            CHECK(&d[105] == p && p->v == 5 && d.size() == 210 && g_live == 210);
        }
        CHECK(g_live == 0);
        // RING: 감긴 채로 자람(머리가 끝 근처일 때)
        {
            Deque<int> d;
            for (int i = 0; i < 8; ++i) { d.pushBack(i); }
            for (int i = 0; i < 6; ++i) { d.popFront(); }
            for (int i = 8; i < 14; ++i) { d.pushBack(i); }   // 감김
            d.pushFront(5);
            for (int i = 0; i < 9; ++i) { CHECK(d[size_t(i)] == i + 5); }
        }
        // 깊은 복사 판·clone 이 원소의 clone() 을 씀
        {
            DeepCopyDeque<Tracked> d;
            for (int i = 0; i < 30; ++i) { d.emplaceBack(i); }
            DeepCopyDeque<Tracked> e(d);
            CHECK(e.size() == 30 && &e[0] != &d[0] && e[29].v == 29 && g_live == 60);
            DeepCopyDeque<Tracked>& alias = e;
            e = alias;
            CHECK(e.size() == 30 && g_live == 60);
            Deque<TrackedU, DequeLayout::CHUNKED> u;
            for (int i = 0; i < 70; ++i) { u.emplaceFront(i); }
            const long c0 = TrackedU::clones;
            Deque<TrackedU, DequeLayout::CHUNKED> uc = u.clone();
            CHECK(TrackedU::clones - c0 == 70 && uc[0].v == 69 && uc[69].v == 0);
            const Deque<TrackedU, DequeLayout::CHUNKED>& cu = uc;
            int sum = 0;
            for (const TrackedU& t : cu) { sum += t.v; }
            CHECK(sum == 69 * 70 / 2);
        }
        CHECK(g_live == 0);
    }
}

void testDeque() {
    dequeRandom<Deque<Tracked>, Tracked>(41, 20000);
    dequeRandom<Deque<Tracked, DequeLayout::CHUNKED>, Tracked>(42, 20000);
    dequeRandom<Deque<int>, int>(43, 20000);
    dequeRandom<Deque<int, DequeLayout::CHUNKED>, int>(44, 20000);
    dequeRandom<DeepCopyDeque<Tracked, DequeLayout::CHUNKED>, Tracked>(45, 6000);
    CHECK(g_live == 0);
    edges();
}
