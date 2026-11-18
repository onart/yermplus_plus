// HashMap·HashSet·DeepCopyHashMap(yr_hash_map.h) 시험 — 거울은 std::unordered_map·unordered_set.

#include "test_common.h"

#include <string>
#include <unordered_map>
#include <unordered_set>

#include "../../../src/core/yr_hash_map.h"

using namespace yr;

namespace {

    /// 표 전체를 돌아 거울과 같은지(열쇠마다 한 번, 값 같음, 수 같음).
    template<class M>
    bool sameMap(const M& m, const std::unordered_map<int, int>& r) {
        if (m.size() != r.size() || m.empty() != r.empty()) { return false; }
        std::unordered_set<int> seen;
        size_t count = 0;
        for (auto it = m.begin(); it != m.end(); ++it) {
            const auto f = r.find(it->first);
            if (f == r.end() || f->second != valOf(it->second)) { return false; }
            if (!seen.insert(it->first).second) { return false; }
            ++count;
        }
        return count == r.size();
    }

    template<class M>
    void mapRandom(M& m, uint64_t seed, int steps, uint32_t keyRange) {
        Rng rng(seed);
        std::unordered_map<int, int> r;
        for (int s = 0; s < steps; ++s) {
            const uint32_t op = rng.below(12);
            const int k = int(rng.below(keyRange));
            const int v = int(rng.below(100000));
            switch (op) {
            case 0:
            case 1: {
                const Pair<Tracked*, bool> res = m.tryEmplace(k, v);
                const bool fresh = r.find(k) == r.end();
                CHECK_STEP(s, op, res.second == fresh);
                if (fresh) { r[k] = v; }
                CHECK_STEP(s, op, res.first && res.first->v == r[k]);
                break;
            }
            case 2:
                m[k].v = v;
                r[k] = v;
                break;
            case 3:
            case 4: {
                const bool had = r.erase(k) != 0;
                CHECK_STEP(s, op, m.erase(k) == had);
                break;
            }
            case 5: {
                // 반복자로 찾아 지우기
                auto it = m.locate(k);
                const bool had = r.find(k) != r.end();
                CHECK_STEP(s, op, (it != m.end()) == had);
                if (had) {
                    CHECK_STEP(s, op, it->first == k && it->second.v == r[k]);
                    m.erase(it);
                    r.erase(k);
                }
                break;
            }
            case 6: {
                const Tracked* f = m.find(k);
                const auto rf = r.find(k);
                CHECK_STEP(s, op, (f != nullptr) == (rf != r.end()) && m.contains(k) == (rf != r.end()));
                if (f) { CHECK_STEP(s, op, f->v == rf->second); }
                const M& cm = m;
                CHECK_STEP(s, op, cm.find(k) == f);
                break;
            }
            case 7:
                // 돌면서 지우기: 값이 홀수인 것(가끔)
                if (rng.below(20) == 0) {
                    for (auto it = m.begin(); it != m.end();) {
                        if (it->second.v & 1) {
                            r.erase(it->first);
                            it = m.erase(it);
                        }
                        else { ++it; }
                    }
                }
                break;
            case 8: {
                const size_t want = rng.below(keyRange);
                const size_t cap0 = m.capacity();
                m.reserve(want);
                CHECK_STEP(s, op, m.capacity() >= cap0);
                // 그 뒤 want 개까지는 다시 배치 없음
                CHECK_STEP(s, op, want * 8 <= m.capacity() * 7 || want == 0);
                break;
            }
            case 9:
                if (rng.below(30) == 0) {
                    m.clear();
                    r.clear();
                    CHECK_STEP(s, op, m.empty() && m.begin() == m.end());
                }
                break;
            case 10: {
                M c = m.clone();
                CHECK_STEP(s, op, sameMap(c, r));
                m = static_cast<M&&>(c);
                CHECK_STEP(s, op, c.empty() && c.begin() == c.end() && !c.contains(k));
                break;
            }
            case 11: {
                M mv(static_cast<M&&>(m));
                CHECK_STEP(s, op, m.empty() && m.capacity() == 0 && m.find(k) == nullptr);
                m.swap(mv);
                CHECK_STEP(s, op, mv.empty());
                break;
            }
            default: break;
            }
            CHECK_STEP(s, op, m.size() == r.size() && g_live == long(r.size()));
            if ((s & 31) == 0) { CHECK_STEP(s, op, sameMap(m, r)); }
        }
        CHECK(sameMap(m, r));
    }

    void stringKeys() {
        HashMap<String, Tracked> m;
        std::unordered_map<std::string, int> r;
        Rng rng(77);
        for (int s = 0; s < 20000; ++s) {
            std::string key = "key" + std::to_string(rng.below(200));
            if (rng.below(4) == 0) { key += "-that-is-long-enough-for-the-heap"; }
            const StringView kv(key.data(), key.size());
            const uint32_t op = rng.below(4);
            const int v = int(rng.below(1000));
            if (op == 0) {
                const bool fresh = r.find(key) == r.end();
                const Pair<Tracked*, bool> res = m.tryEmplace(kv, v);   // 열쇠는 K(StringView) 로 만들어짐
                CHECK_STEP(s, op, res.second == fresh);
                if (fresh) { r[key] = v; }
            }
            else if (op == 1) {
                CHECK_STEP(s, op, m.erase(kv) == (r.erase(key) != 0));
            }
            else {
                // StringView 로 찾기(할당 없음)·const char* 로 찾기
                const Tracked* f = m.find(kv);
                const auto rf = r.find(key);
                CHECK_STEP(s, op, (f != nullptr) == (rf != r.end()) && (!f || f->v == rf->second));
                CHECK_STEP(s, op, m.contains(key.c_str()) == (rf != r.end()));
            }
            CHECK_STEP(s, op, m.size() == r.size() && g_live == long(r.size()));
        }
        size_t n = 0;
        for (const auto& e : m) {
            const auto rf = r.find(std::string(e.first.data(), e.first.size()));
            CHECK(rf != r.end() && rf->second == e.second.v);
            ++n;
        }
        CHECK(n == r.size());
        HashMap<String, Tracked> c = m.clone();
        CHECK(c.size() == m.size() && g_live == long(2 * r.size()));
    }

    template<class S>
    void setRandom(uint64_t seed, int steps) {
        S m;
        std::unordered_set<int> r;
        Rng rng(seed);
        for (int s = 0; s < steps; ++s) {
            const uint32_t op = rng.below(6);
            const int k = int(rng.below(500)) - 250;
            switch (op) {
            case 0:
            case 1: CHECK_STEP(s, op, m.insert(k) == r.insert(k).second); break;
            case 2: CHECK_STEP(s, op, m.erase(k) == (r.erase(k) != 0)); break;
            case 3: CHECK_STEP(s, op, m.contains(k) == (r.count(k) != 0)); break;
            case 4: {
                S c = m.clone();
                CHECK_STEP(s, op, c.size() == r.size());
                for (int x : c) { CHECK_STEP(s, op, r.count(x) == 1); }
                break;
            }
            case 5:
                if (rng.below(50) == 0) {
                    m.clear();
                    r.clear();
                }
                break;
            default: break;
            }
            CHECK_STEP(s, op, m.size() == r.size());
        }
        size_t n = 0;
        for (int x : m) {
            CHECK(r.count(x) == 1);
            ++n;
        }
        CHECK(n == r.size());
    }

    enum class Color : uint8_t { RED, GREEN, BLUE };

    void edges() {
        // 빈 표: 할당 없음, 찾기·지우기·비우기 안전
        {
            HashMap<int, Tracked> e;
            CHECK(e.empty() && e.capacity() == 0 && e.begin() == e.end() && e.find(3) == nullptr && !e.contains(3) && !e.erase(3));
            e.clear();
            HashMap<int, Tracked> c = e.clone();
            CHECK(c.empty());
            HashSet<int> es;
            CHECK(es.begin() == es.end() && !es.contains(0));
        }
        // 원소 하나
        {
            HashMap<int, Tracked> one;
            one[5].v = 50;
            CHECK(one.size() == 1 && one.begin()->first == 5 && one.begin()->second.v == 50 && g_live == 1);
            CHECK(!one.tryEmplace(5, 7).second && one.find(5)->v == 50);
            auto it = one.erase(one.begin());
            CHECK(it == one.end() && one.empty() && g_live == 0);
        }
        // reserve 뒤 그만큼 넣어도 다시 배치 없음(원소 자리 그대로)
        {
            HashMap<int, Tracked> m;
            m.reserve(100);
            const size_t cap = m.capacity();
            CHECK(cap >= 100 && (cap & (cap - 1)) == 0);
            const Tracked* first = m.tryEmplace(0, 0).first;
            for (int i = 1; i < 100; ++i) { m.tryEmplace(i, i); }
            CHECK(m.capacity() == cap && m.find(0) == first && m.size() == 100);
        }
        CHECK(g_live == 0);
        // 지운 칸이 쌓이는 흐름(넣고 지우기를 끝없이): 용량이 자라지 않고 찾기가 끝남
        {
            HashMap<int, int> m;
            for (int i = 0; i < 200000; ++i) {
                m.tryEmplace(i, i);
                if (i >= 5) { CHECK(m.erase(i - 5)); }
            }
            CHECK(m.size() == 5 && m.capacity() <= 16);
            for (int i = 0; i < 200000 - 5; i += 9973) { CHECK(!m.contains(i)); }
            for (int i = 200000 - 5; i < 200000; ++i) { CHECK(m.find(i) && *m.find(i) == i); }
        }
        // 깊은 복사 판
        {
            DeepCopyHashMap<int, Tracked> d;
            for (int i = 0; i < 20; ++i) { d.tryEmplace(i, i * 2); }
            DeepCopyHashMap<int, Tracked> e(d);
            CHECK(e.size() == 20 && e.find(7)->v == 14 && e.find(7) != d.find(7) && g_live == 40);
            e.find(7)->v = 0;
            CHECK(d.find(7)->v == 14);
            DeepCopyHashMap<int, Tracked>& alias = e;
            e = alias;
            CHECK(e.size() == 20 && g_live == 40);
            DeepCopyHashSet<int> ds;
            ds.insert(1);
            DeepCopyHashSet<int> ds2 = ds;
            CHECK(ds2.contains(1) && ds2.size() == 1);
        }
        CHECK(g_live == 0);
        // clone 이 값의 clone() 을 씀(이동만 되는 값)
        {
            HashMap<int, TrackedU> u;
            for (int i = 0; i < 10; ++i) { u.tryEmplace(i, i); }
            const long c0 = TrackedU::clones;
            HashMap<int, TrackedU> c = u.clone();
            CHECK(TrackedU::clones - c0 == 10 && c.find(9)->v == 9 && g_live == 20);
        }
        CHECK(g_live == 0);
        // 기본 해시: 열거·포인터
        {
            HashMap<Color, int> cm;
            cm[Color::GREEN] = 2;
            CHECK(cm.find(Color::GREEN) && *cm.find(Color::GREEN) == 2 && !cm.contains(Color::RED));
            int xs[4] = {};
            HashSet<int*> ps;
            for (int& x : xs) { ps.insert(&x); }
            CHECK(ps.size() == 4 && ps.contains(&xs[2]) && !ps.insert(&xs[3]));
        }
    }
}

void testHashMap() {
    {
        HashMap<int, Tracked> m;
        mapRandom(m, 21, 40000, 300);
    }
    CHECK(g_live == 0);
    {
        HashMap<int, Tracked> m;
        mapRandom(m, 22, 20000, 20);   // 열쇠가 적어 지운 칸·같은 열쇠가 많음
    }
    {
        DeepCopyHashMap<int, Tracked> m;
        mapRandom(m, 23, 10000, 3000);
    }
    CHECK(g_live == 0);
    stringKeys();
    CHECK(g_live == 0);
    setRandom<HashSet<int>>(24, 30000);
    edges();
}
