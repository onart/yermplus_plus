// Map·Set·MultiMap(yr_map.h, MapLink NONE·LIST 둘 다) 시험 — 거울은 std::map·set·multimap.

#include "test_common.h"

#include <map>
#include <set>
#include <string>
#include <vector>

#include "../../../src/core/yr_map.h"
#include "../../../src/core/yr_string.h"

using namespace yr;

namespace {

    /// 차례대로 돌아 거울과 같은지(열쇠·값·수, 처음·끝).
    template<class M, class R>
    bool sameOrdered(const M& m, const R& r) {
        if (m.size() != r.size() || m.empty() != r.empty()) { return false; }
        auto ri = r.begin();
        for (auto it = m.begin(); it != m.end(); ++it, ++ri) {
            if (ri == r.end() || it->first != ri->first || valOf(it->second) != ri->second) { return false; }
        }
        if (ri != r.end()) { return false; }
        if (r.empty()) { return m.first() == nullptr && m.last() == nullptr; }
        return m.first()->first == r.begin()->first && m.last()->first == r.rbegin()->first;
    }

    /// 반복자가 가리키는 열쇠가 거울의 반복자와 같은지(둘 다 끝이면 같음).
    template<class M, class It, class RIt, class R>
    bool sameAt(const M& m, It it, RIt ri, const R& r) {
        if (ri == r.end()) { return it == m.end(); }
        return it != m.end() && it->first == ri->first && valOf(it->second) == ri->second;
    }

    template<class M>
    void mapRandom(uint64_t seed, int steps, uint32_t keyRange) {
        M m;
        std::map<int, int> r;
        Rng rng(seed);
        for (int s = 0; s < steps; ++s) {
            const uint32_t op = rng.below(13);
            const int k = int(rng.below(keyRange));
            const int v = int(rng.below(100000));
            switch (op) {
            case 0:
            case 1: {
                const Pair<Tracked*, bool> res = m.tryEmplace(k, v);
                const auto ins = r.emplace(k, v);
                CHECK_STEP(s, op, res.second == ins.second && res.first->v == ins.first->second);
                break;
            }
            case 2:
                m[k].v = v;
                r[k] = v;
                break;
            case 3:
                CHECK_STEP(s, op, m.erase(k) == r.erase(k));
                break;
            case 4: {
                auto it = m.locate(k);
                auto ri = r.find(k);
                CHECK_STEP(s, op, sameAt(m, it, ri, r));
                if (ri != r.end()) {
                    auto next = m.erase(it);
                    ri = r.erase(ri);
                    CHECK_STEP(s, op, sameAt(m, next, ri, r));
                }
                break;
            }
            case 5: {
                Tracked* f = m.find(k);
                const auto rf = r.find(k);
                CHECK_STEP(s, op, (f != nullptr) == (rf != r.end()) && m.contains(k) == (rf != r.end()));
                if (f) { CHECK_STEP(s, op, f->v == rf->second); }
                break;
            }
            case 6:
                CHECK_STEP(s, op, sameAt(m, m.lowerBound(k), r.lower_bound(k), r));
                CHECK_STEP(s, op, sameAt(m, m.upperBound(k), r.upper_bound(k), r));
                break;
            case 7:
                CHECK_STEP(s, op, r.empty() ? (m.first() == nullptr && m.last() == nullptr)
                                            : (m.first()->first == r.begin()->first && m.last()->first == r.rbegin()->first &&
                                               m.last()->second.v == r.rbegin()->second));
                break;
            case 8:
                // 풀 고정(그 뒤 넘는 노드는 하나씩 — 정렬·찾기는 그대로)
                if (rng.below(10) == 0) {
                    const size_t want = rng.below(keyRange);
                    m.reserve(want);
                    CHECK_STEP(s, op, m.poolCapacity() >= want);
                }
                break;
            case 9:
                if (rng.below(25) == 0) {
                    m.clear();
                    r.clear();
                    CHECK_STEP(s, op, m.empty() && m.begin() == m.end());
                }
                break;
            case 10: {
                M c = m.clone();
                CHECK_STEP(s, op, sameOrdered(c, r));
                m = static_cast<M&&>(c);
                CHECK_STEP(s, op, c.empty() && c.begin() == c.end() && c.first() == nullptr);
                break;
            }
            case 11: {
                M mv(static_cast<M&&>(m));
                CHECK_STEP(s, op, m.empty() && m.find(k) == nullptr);
                m.swap(mv);
                break;
            }
            case 12:
                // 돌면서 지우기(짝수 값, 가끔)
                if (rng.below(15) == 0) {
                    for (auto it = m.begin(); it != m.end();) {
                        if ((it->second.v & 1) == 0) {
                            r.erase(it->first);
                            it = m.erase(it);
                        }
                        else { ++it; }
                    }
                }
                break;
            default: break;
            }
            CHECK_STEP(s, op, m.size() == r.size() && g_live == long(r.size()));
            if ((s & 15) == 0) { CHECK_STEP(s, op, sameOrdered(m, r)); }
        }
        CHECK(sameOrdered(m, r));
    }

    template<class M>
    void multiRandom(uint64_t seed, int steps, uint32_t keyRange) {
        M m;
        std::multimap<int, int> r;
        Rng rng(seed);
        for (int s = 0; s < steps; ++s) {
            const uint32_t op = rng.below(9);
            const int k = int(rng.below(keyRange));
            const int v = int(rng.below(100000));
            switch (op) {
            case 0:
            case 1:
            case 2: {
                Tracked& got = m.insert(k, v);
                CHECK_STEP(s, op, got.v == v);
                r.emplace(k, v);   // 같은 열쇠 범위의 끝에 붙음(넣은 차례)
                break;
            }
            case 3:
                CHECK_STEP(s, op, m.erase(k) == r.erase(k));
                break;
            case 4: {
                // 같은 열쇠 중 처음을 지움
                auto it = m.locate(k);
                auto ri = r.lower_bound(k);
                if (ri != r.end() && ri->first != k) { ri = r.end(); }
                CHECK_STEP(s, op, sameAt(m, it, ri, r));
                if (ri != r.end()) {
                    auto next = m.erase(it);
                    ri = r.erase(ri);
                    CHECK_STEP(s, op, sameAt(m, next, ri, r));
                }
                break;
            }
            case 5:
                CHECK_STEP(s, op, sameAt(m, m.lowerBound(k), r.lower_bound(k), r));
                CHECK_STEP(s, op, sameAt(m, m.upperBound(k), r.upper_bound(k), r));
                CHECK_STEP(s, op, m.contains(k) == (r.count(k) != 0));
                break;
            case 6: {
                M c = m.clone();
                CHECK_STEP(s, op, sameOrdered(c, r));
                m = static_cast<M&&>(c);
                break;
            }
            case 7:
                if (rng.below(30) == 0) {
                    m.clear();
                    r.clear();
                }
                break;
            case 8:
                if (rng.below(10) == 0) { m.reserve(rng.below(keyRange * 2)); }
                break;
            default: break;
            }
            CHECK_STEP(s, op, m.size() == r.size() && g_live == long(r.size()));
            if ((s & 15) == 0) { CHECK_STEP(s, op, sameOrdered(m, r)); }
        }
        CHECK(sameOrdered(m, r));
    }

    template<class S>
    void setRandom(uint64_t seed, int steps) {
        S m;
        std::set<int> r;
        Rng rng(seed);
        for (int s = 0; s < steps; ++s) {
            const uint32_t op = rng.below(6);
            const int k = int(rng.below(400)) - 200;
            switch (op) {
            case 0:
            case 1: CHECK_STEP(s, op, m.insert(k) == r.insert(k).second); break;
            case 2: CHECK_STEP(s, op, m.erase(k) == r.erase(k)); break;
            case 3: {
                auto lb = m.lowerBound(k);
                auto rl = r.lower_bound(k);
                CHECK_STEP(s, op, rl == r.end() ? lb == m.end() : (lb != m.end() && *lb == *rl));
                CHECK_STEP(s, op, m.contains(k) == (r.count(k) != 0));
                break;
            }
            case 4: {
                S c = m.clone();
                m = static_cast<S&&>(c);
                break;
            }
            case 5:
                if (rng.below(40) == 0) {
                    m.clear();
                    r.clear();
                }
                break;
            default: break;
            }
            CHECK_STEP(s, op, m.size() == r.size());
            if ((s & 15) == 0) {
                auto ri = r.begin();
                bool ok = true;
                for (int x : m) {
                    if (ri == r.end() || *ri != x) { ok = false; }
                    if (ri != r.end()) { ++ri; }
                }
                CHECK_STEP(s, op, ok && ri == r.end());
            }
        }
    }

    void edges() {
        // 빈 표
        {
            Map<int, Tracked> e;
            CHECK(e.empty() && e.begin() == e.end() && e.first() == nullptr && e.last() == nullptr && e.find(1) == nullptr);
            CHECK(e.lowerBound(0) == e.end() && e.upperBound(0) == e.end() && e.erase(1) == 0 && e.poolCapacity() == 0);
            e.clear();
            Map<int, Tracked> c = e.clone();
            CHECK(c.empty());
        }
        // 원소 하나
        {
            Map<int, Tracked, MapLink::LIST> one;
            one.tryEmplace(3, 30);
            CHECK(one.size() == 1 && one.first() == one.last() && one.first()->second.v == 30 && g_live == 1);
            auto it = one.erase(one.begin());
            CHECK(it == one.end() && one.empty() && one.first() == nullptr && g_live == 0);
        }
        // 원소 자리는 끝까지 그대로(풀 덩이가 움직이지 않음)
        {
            Map<int, Tracked> m;
            Tracked* p = m.tryEmplace(500, 1).first;
            for (int i = 0; i < 3000; ++i) { m.tryEmplace(i * 7 % 1000 + 1000, i); }
            CHECK(m.find(500) == p && p->v == 1);
        }
        CHECK(g_live == 0);
        // reserve: 풀을 n 개로 고정, 넘는 노드는 하나씩, clear 는 덩이를 다시 씀
        {
            Map<int, Tracked> m;
            m.reserve(16);
            CHECK(m.poolCapacity() == 16);
            for (int i = 0; i < 40; ++i) { m.tryEmplace(i, i); }
            CHECK(m.poolCapacity() == 16 && m.size() == 40 && g_live == 40);
            for (int i = 0; i < 40; i += 2) { CHECK(m.erase(i) == 1); }
            CHECK(m.size() == 20 && g_live == 20);
            m.clear();
            CHECK(m.empty() && m.poolCapacity() == 16 && g_live == 0);
            for (int i = 0; i < 20; ++i) { m.tryEmplace(-i, i); }
            CHECK(m.size() == 20 && m.first()->first == -19 && m.last()->first == 0);
            Map<int, Tracked> c = m.clone();
            CHECK(c.poolCapacity() == 16 && c.size() == 20 && g_live == 40);
        }
        CHECK(g_live == 0);
        // 다른 타입으로 찾기(Map<String> 을 StringView 로)
        {
            Map<String, Tracked> m;
            m.tryEmplace("banana", 2);
            m.tryEmplace("apple", 1);
            m.tryEmplace(StringView("cherry-is-a-long-key-on-the-heap"), 3);
            CHECK(m.find(StringView("apple"))->v == 1 && m.find("banana")->v == 2 && m.find(StringView("cherry-is-a-long-key-on-the-heap")));
            CHECK(m.first()->first == "apple" && m.last()->first.startsWith("cherry"));
            CHECK(m.lowerBound(StringView("b"))->first == "banana");
            CHECK(m.erase(StringView("banana")) == 1 && !m.contains("banana"));
            Set<String> ss;
            CHECK(ss.insert("z") && ss.insert("a") && !ss.insert(StringView("z")));
            CHECK(*ss.begin() == "a" && ss.contains(StringView("z")));
        }
        CHECK(g_live == 0);
        // 깊은 복사 판·clone 이 값의 clone() 을 씀
        {
            DeepCopyMap<int, Tracked> d;
            for (int i = 0; i < 10; ++i) { d.tryEmplace(i, i); }
            DeepCopyMap<int, Tracked> e(d);
            CHECK(e.size() == 10 && e.find(3) != d.find(3) && g_live == 20);
            DeepCopyMap<int, Tracked>& alias = e;
            e = alias;
            CHECK(e.size() == 10 && g_live == 20);
            DeepCopySet<int> ds;
            ds.insert(4);
            DeepCopySet<int> ds2 = ds;
            CHECK(ds2.contains(4));
            DeepCopyMultiMap<int, Tracked> dm;
            dm.insert(1, 1);
            dm.insert(1, 2);
            DeepCopyMultiMap<int, Tracked> dm2 = dm;
            CHECK(dm2.size() == 2 && dm2.erase(1) == 2 && dm.size() == 2);
            Map<int, TrackedU> u;
            for (int i = 0; i < 5; ++i) { u.tryEmplace(i, i); }
            const long c0 = TrackedU::clones;
            Map<int, TrackedU> uc = u.clone();
            CHECK(TrackedU::clones - c0 == 5 && uc.find(4)->v == 4);
        }
        CHECK(g_live == 0);
        // MultiMap: 같은 열쇠는 넣은 차례대로
        {
            MultiMap<int, Tracked, MapLink::LIST> mm;
            mm.insert(2, 1);
            mm.insert(1, 0);
            mm.insert(2, 2);
            mm.insert(2, 3);
            std::vector<int> got;
            for (auto& e : mm) { got.push_back(e.second.v); }
            CHECK(got.size() == 4 && got[0] == 0 && got[1] == 1 && got[2] == 2 && got[3] == 3);
            CHECK(mm.locate(2)->second.v == 1);
        }
        CHECK(g_live == 0);
    }
}

void testMap() {
    mapRandom<Map<int, Tracked>>(31, 30000, 400);
    mapRandom<Map<int, Tracked, MapLink::LIST>>(32, 30000, 400);
    mapRandom<Map<int, Tracked>>(33, 10000, 12);
    mapRandom<DeepCopyMap<int, Tracked, MapLink::LIST>>(34, 8000, 2000);
    CHECK(g_live == 0);
    multiRandom<MultiMap<int, Tracked>>(35, 20000, 40);
    multiRandom<MultiMap<int, Tracked, MapLink::LIST>>(36, 20000, 40);
    CHECK(g_live == 0);
    setRandom<Set<int>>(37, 20000);
    setRandom<Set<int, MapLink::LIST>>(38, 20000);
    edges();
}
