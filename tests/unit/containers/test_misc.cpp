// Piecewise(yr_piecewise.h)·PtrMap(yr_ptrmap.h)·TicketVector(yr_ticket_vector.h)·Pair(yr_pair.h) 시험.
// 거울은 std::vector·std::unordered_map·std::map.

#include "test_common.h"

#include <map>
#include <set>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../../../src/core/yr_pair.h"
#include "../../../src/core/yr_piecewise.h"
#include "../../../src/core/yr_ptrmap.h"
#include "../../../src/core/yr_string.h"
#include "../../../src/core/yr_ticket_vector.h"

using namespace yr;

namespace {

    // ---------------------------------------------------------------- Piecewise

    /// 무작위 넣기·빼기·비우기·줄이기. 살아 있는 원소의 주소는 끝까지 그대로여야 함(주소 거울 ptrs).
    template<class P, class T>
    void piecewiseRandom(uint64_t seed, int steps) {
        constexpr bool TR = std::is_same_v<T, Tracked>;
        P p;
        std::vector<int> r;
        std::vector<const T*> ptrs;
        Rng rng(seed);
        for (int s = 0; s < steps; ++s) {
            const bool grow = ((s / 1500) & 1) == 0;
            const uint32_t op = rng.below(8);
            const int x = int(rng.below(1000));
            switch (op) {
            case 0:
            case 1:
            case 2: {
                T& e = p.emplace_back(x);
                CHECK_STEP(s, op, valOf(e) == x && &e == &p.back());
                r.push_back(x);
                ptrs.push_back(&e);
                break;
            }
            case 3:
            case 4:
                if (!r.empty() && (!grow || rng.below(3) == 0)) {
                    p.pop_back();
                    r.pop_back();
                    ptrs.pop_back();
                }
                break;
            case 5:
                if (rng.below(4) == 0) { p.shrink(); }
                break;
            case 6:
                if (rng.below(60) == 0) {
                    p.clear();
                    if (rng.below(2)) { p.shrink(); }
                    r.clear();
                    ptrs.clear();
                    CHECK_STEP(s, op, p.empty() && p.begin() == p.end());
                }
                break;
            case 7:
                if (!r.empty()) {
                    const size_t i = rng.below(uint32_t(r.size()));
                    p[i] = T(x);
                    r[i] = x;
                }
                break;
            default: break;
            }
            CHECK_STEP(s, op, p.size() == r.size() && p.empty() == r.empty());
            CHECK_STEP(s, op, g_live == (TR ? long(r.size()) : 0));
            if ((s & 15) == 0 || r.size() < 10) {
                bool ok = true;
                for (size_t i = 0; i < r.size(); ++i) {
                    if (valOf(p[i]) != r[i] || &p[i] != ptrs[i]) { ok = false; }
                }
                // 반복자(조각 캐시)·const 반복자
                size_t i = 0;
                for (auto it = p.begin(); it != p.end(); ++it, ++i) {
                    if (i >= r.size() || valOf(*it) != r[i]) { ok = false; }
                }
                const P& cp = p;
                size_t j = 0;
                for (const T& e : cp) {
                    if (j >= r.size() || &e != ptrs[j]) { ok = false; }
                    ++j;
                }
                CHECK_STEP(s, op, ok && i == r.size() && j == r.size());
            }
        }
    }

    void piecewiseEdges() {
        // 빈 것: 할당 없음
        {
            Piecewise<Tracked, 8> e;
            CHECK(e.empty() && e.size() == 0 && e.begin() == e.end() && e.cbegin() == e.cend());
            e.clear();
            e.shrink();
            Piecewise<Tracked, 8> m(static_cast<Piecewise<Tracked, 8>&&>(e));
            CHECK(m.empty());
        }
        // 반복자 산수·비교·iterator → const_iterator·조각 단위 순회(runAt)
        {
            Piecewise<int, 3, 5> p;   // 2 의 거듭제곱이 아닌 두 단계
            static_assert(Piecewise<int, 3, 5>::PIECE == 5 && Piecewise<int, 3, 5>::SPAN == 15, "radix");
            for (int i = 0; i < 100; ++i) { p.emplace_back(i); }
            auto it = p.begin();
            it += 37;
            CHECK(*it == 37 && it[3] == 40 && *(it - 30) == 7 && *(5 + it) == 42);
            --it;
            CHECK(*it == 36);
            auto it2 = it++;
            CHECK(*it2 == 36 && *it == 37 && it - it2 == 1 && it2 < it && it > it2 && it2 <= it && it >= it2 && it != it2);
            Piecewise<int, 3, 5>::const_iterator ci = it;
            CHECK(ci == it && *ci == 37);
            Piecewise<int, 3, 5> other;
            other.emplace_back(0);
            CHECK(!(other.begin() == p.begin()));   // 다른 그릇의 반복자는 같지 않음
            long sum = 0;
            for (size_t i = 0; i < p.size();) {
                size_t n = p.runAt(i);
                if (n > p.size() - i) { n = p.size() - i; }
                const int* q = &p[i];
                for (size_t k = 0; k < n; ++k) { sum += q[k]; }
                i += n;
            }
            CHECK(sum == 99 * 100 / 2);
            // 이동 대입: 옮긴 쪽은 빔
            Piecewise<int, 3, 5> m;
            m.emplace_back(5);
            m = static_cast<Piecewise<int, 3, 5>&&>(p);
            CHECK(m.size() == 100 && m[99] == 99 && p.empty());
            Piecewise<int, 3, 5>& alias = m;
            m = static_cast<Piecewise<int, 3, 5>&&>(alias);
            CHECK(m.size() == 100 && m.back() == 99);
        }
        // 과정렬 원소
        {
            struct alignas(64) Wide { int v; };
            Piecewise<Wide, 4> w;
            for (int i = 0; i < 20; ++i) { CHECK((reinterpret_cast<uintptr_t>(&w.emplace_back(Wide{ i })) & 63) == 0); }
        }
    }

    // ---------------------------------------------------------------- PtrMap

    alignas(8) char g_keys[8 * 1024];
    const void* keyAt(uint32_t i) { return &g_keys[size_t(i) * 8]; }

    void ptrMapRandom(uint64_t seed, int steps, uint32_t keyRange) {
        PtrMap<Tracked> m;
        std::unordered_map<const void*, int> r;
        Rng rng(seed);
        for (int s = 0; s < steps; ++s) {
            const uint32_t op = rng.below(9);
            const void* k = keyAt(rng.below(keyRange));
            const int v = int(rng.below(100000));
            switch (op) {
            case 0:
            case 1: {
                bool inserted = false;
                Tracked& got = m.insert(k, Tracked(v), &inserted);
                const auto ins = r.emplace(k, v);
                CHECK_STEP(s, op, inserted == ins.second && got.v == ins.first->second);
                break;
            }
            case 2:
            case 3:
                CHECK_STEP(s, op, m.erase(k) == (r.erase(k) != 0));
                break;
            case 4: {
                Tracked* f = m.find(k);
                const auto rf = r.find(k);
                CHECK_STEP(s, op, (f != nullptr) == (rf != r.end()) && (!f || f->v == rf->second));
                if (f) {
                    CHECK_STEP(s, op, m.probesFor(k) >= 1 && m.probesFor(k) <= m.capacity());
                    f->v = v;
                    rf->second = v;
                }
                break;
            }
            case 5:
                if (rng.below(8) == 0) {
                    const size_t want = rng.below(keyRange);
                    m.reserve(want);
                    CHECK_STEP(s, op, m.capacity() * 3 >= (want + 1) * 4);
                }
                break;
            case 6:
                if (rng.below(40) == 0) {
                    if (rng.below(2)) { m.clear(); }
                    else {
                        m.release();
                        CHECK_STEP(s, op, m.capacity() == 0);
                    }
                    r.clear();
                }
                break;
            case 7: {
                PtrMap<Tracked> mv(static_cast<PtrMap<Tracked>&&>(m));
                CHECK_STEP(s, op, m.empty() && m.capacity() == 0 && m.find(k) == nullptr);
                m = static_cast<PtrMap<Tracked>&&>(mv);
                CHECK_STEP(s, op, mv.empty());
                break;
            }
            case 8:
                CHECK_STEP(s, op, m.find(nullptr) == nullptr && !m.erase(nullptr) && m.probesFor(nullptr) == 0);
                break;
            default: break;
            }
            CHECK_STEP(s, op, m.size() == r.size() && m.empty() == r.empty() && g_live == long(r.size()));
            CHECK_STEP(s, op, m.capacity() == 0 || m.size() * 4 <= m.capacity() * 3);
            if ((s & 31) == 0) {
                // 모든 원소를 돌아 거울과 같은지, 모든 열쇠를 찾을 수 있는지(뒤로 당기기 삭제가 사슬을 끊지 않았는지)
                size_t n = 0;
                bool ok = true;
                m.forEach([&](const void* key, Tracked& val) {
                    const auto rf = r.find(key);
                    if (rf == r.end() || rf->second != val.v) { ok = false; }
                    ++n;
                });
                for (const auto& e : r) {
                    const Tracked* f = m.find(e.first);
                    if (!f || f->v != e.second) { ok = false; }
                }
                CHECK_STEP(s, op, ok && n == r.size());
            }
        }
    }

    void ptrMapEdges() {
        {
            PtrMap<Tracked> e;
            CHECK(e.empty() && e.capacity() == 0 && e.find(keyAt(0)) == nullptr && !e.erase(keyAt(0)) && e.probesFor(keyAt(0)) == 0);
            e.clear();
            e.release();
            int n = 0;
            e.forEach([&](const void*, Tracked&) { ++n; });
            CHECK(n == 0);
            const PtrMap<Tracked>& ce = e;
            CHECK(ce.find(keyAt(1)) == nullptr);
        }
        // 원소 하나·같은 열쇠 다시 넣기는 기존 값(새 값은 버림)
        {
            PtrMap<Tracked> m;
            bool ins = false;
            m.insert(keyAt(3), Tracked(30), &ins);
            CHECK(ins && m.size() == 1 && m.capacity() == PtrMap<Tracked>::MIN_CAPACITY && g_live == 1);
            Tracked& again = m.insert(keyAt(3), Tracked(99), &ins);
            CHECK(!ins && again.v == 30 && g_live == 1);
            m.insert(keyAt(4), Tracked(40));   // inserted 는 nullptr 이어도 됨
            CHECK(m.erase(keyAt(3)) && !m.erase(keyAt(3)) && m.size() == 1 && m.find(keyAt(4))->v == 40 && g_live == 1);
        }
        CHECK(g_live == 0);
        // reserve 뒤 그만큼은 다시 배치 없음
        {
            PtrMap<Tracked> m;
            m.reserve(100);
            const size_t cap = m.capacity();
            for (uint32_t i = 0; i < 100; ++i) { m.insert(keyAt(i), Tracked(int(i))); }
            CHECK(m.capacity() == cap && m.size() == 100);
        }
        CHECK(g_live == 0);
        // 꽉 찬 사슬에서 지우기: 같은 칸으로 몰리는 열쇠가 아니어도 감김(끝 → 처음)을 지나는 사슬을 많이 만듦
        {
            PtrMap<int> m;
            std::unordered_map<const void*, int> r;
            Rng rng(99);
            for (int round = 0; round < 200; ++round) {
                for (uint32_t i = 0; i < 12; ++i) {
                    const void* k = keyAt(rng.below(1024));
                    m.insert(k, int(i));
                    r.emplace(k, int(i));
                }
                while (r.size() > 3) {
                    const void* k = r.begin()->first;
                    CHECK(m.erase(k));
                    r.erase(r.begin());
                    for (const auto& e : r) { CHECK(m.find(e.first) && *m.find(e.first) == e.second); }
                }
            }
            CHECK(m.size() == r.size() && m.capacity() == 32);   // 많아야 15 개(3 + 12) → 32 칸에서 멈춤
        }
    }

    // ---------------------------------------------------------------- TicketVector

    void ticketRandom(uint64_t seed, int steps) {
        // 티켓은 TicketVector 보다 먼저 사라져야 함 — 그래서 tv 를 먼저 선언(소멸은 거꾸로)
        TicketVector<Tracked, 4> tv;
        constexpr int H = 48;
        std::vector<UniqueTicket> tickets(H);
        std::map<int, int> r;                 // 손잡이 번호 → 값
        std::map<int, const Tracked*> addr;   // 손잡이 번호 → 원소 주소(해지될 때까지 그대로)
        Rng rng(seed);
        for (int s = 0; s < steps; ++s) {
            const uint32_t op = rng.below(7);
            const int h = int(rng.below(H)), g = int(rng.below(H));
            const int v = int(rng.below(1000));
            switch (op) {
            case 0:
            case 1:
                if (!tickets[size_t(h)]) {
                    tickets[size_t(h)] = tv.emplace(v);
                    r[h] = v;
                    addr[h] = tv.find(tickets[size_t(h)]);
                }
                break;
            case 2:
                tickets[size_t(h)].reset();
                r.erase(h);
                addr.erase(h);
                break;
            case 3:
                // 손잡이 옮기기(옛 g 의 원소는 해지)
                if (h != g) {
                    tickets[size_t(g)] = static_cast<UniqueTicket&&>(tickets[size_t(h)]);
                    CHECK_STEP(s, op, !tickets[size_t(h)]);
                    r.erase(g);
                    addr.erase(g);
                    if (r.count(h)) {
                        r[g] = r[h];
                        addr[g] = addr[h];
                        r.erase(h);
                        addr.erase(h);
                    }
                }
                break;
            case 4: {
                Tracked* f = tv.find(tickets[size_t(h)]);
                const auto rf = r.find(h);
                CHECK_STEP(s, op, (f != nullptr) == (rf != r.end()) && (!f || (f->v == rf->second && f == addr[h])));
                if (f) {
                    f->v = v;
                    r[h] = v;
                }
                break;
            }
            case 5: {
                // 칸 순서 순회: 살아 있는 것을 꼭 한 번씩
                std::multiset<int> seen, want;
                for (const auto& e : r) { want.insert(e.second); }
                tv.forEach([&](Tracked& t) { seen.insert(t.v); });
                CHECK_STEP(s, op, seen == want);
                break;
            }
            case 6:
                if (rng.below(40) == 0) {
                    for (UniqueTicket& t : tickets) { t.reset(); }
                    r.clear();
                    addr.clear();
                }
                break;
            default: break;
            }
            CHECK_STEP(s, op, tv.size() == r.size() && tv.empty() == r.empty() && g_live == long(r.size()));
        }
        tickets.clear();
        CHECK(tv.empty() && g_live == 0);
    }

    void ticketEdges() {
        {
            TicketVector<Tracked> tv;
            CHECK(tv.empty() && tv.size() == 0);
            UniqueTicket none;
            CHECK(!none && tv.find(none) == nullptr);
            int n = 0;
            tv.forEach([&](Tracked&) { ++n; });
            CHECK(n == 0);
            // 다른 그릇의 티켓은 nullptr
            TicketVector<Tracked> other;
            UniqueTicket t = other.emplace(1);
            CHECK(t && tv.find(t) == nullptr && other.find(t)->v == 1);
        }
        CHECK(g_live == 0);
        {
            TicketVector<Tracked, 2> tv;
            UniqueTicket a = tv.emplace(1);
            UniqueTicket b = tv.emplace(2);
            UniqueTicket c = tv.emplace(3);
            Tracked* pb = tv.find(b);
            // 해지한 번호를 다음 등록이 먼저 씀(같은 칸 → 같은 주소)
            b.reset();
            CHECK(!b && tv.size() == 2 && g_live == 2);
            UniqueTicket d = tv.emplace(4);
            CHECK(tv.find(d) == pb && pb->v == 4);
            // 순회 중 해지: 지운 원소는 건너뜀(첫 방문에서 나머지를 모두 해지)
            int visits = 0;
            UniqueTicket* all[3] = { &a, &c, &d };
            tv.forEach([&](Tracked& t) {
                ++visits;
                for (UniqueTicket* u : all) {
                    if (tv.find(*u) != &t) { u->reset(); }
                }
            });
            CHECK(visits == 1 && tv.size() == 1 && g_live == 1);
        }
        CHECK(g_live == 0);
        // 칸이 많아 비트 단어가 여럿(64 넘게)·순회가 칸 순서
        {
            TicketVector<int, 64> tv;
            std::vector<UniqueTicket> ts;
            for (int i = 0; i < 200; ++i) { ts.push_back(tv.emplace(i)); }
            for (int i = 0; i < 200; i += 3) { ts[size_t(i)].reset(); }
            int prev = -1, count = 0;
            bool ordered = true;
            tv.forEach([&](int& x) {
                if (x <= prev) { ordered = false; }
                prev = x;
                ++count;
            });
            CHECK(ordered && count == 200 - 67 && tv.size() == 133);
        }
    }
}

void testPiecewise() {
    piecewiseRandom<Piecewise<Tracked, 8>, Tracked>(51, 20000);
    piecewiseRandom<Piecewise<Tracked, 3, 5>, Tracked>(52, 20000);
    piecewiseRandom<Piecewise<int, 100>, int>(53, 20000);
    piecewiseRandom<Piecewise<Tracked, 2, 2, 3>, Tracked>(54, 10000);
    CHECK(g_live == 0);
    piecewiseEdges();
}

void testPtrMap() {
    ptrMapRandom(61, 40000, 600);
    ptrMapRandom(62, 20000, 24);
    ptrMapEdges();
}

void testTicketVector() {
    ticketRandom(71, 30000);
    ticketEdges();
}

void testPair() {
    {
        Pair<int, Tracked> p{ 1, Tracked(2) };
        auto& [a, b] = p;
        CHECK(a == 1 && b.v == 2);
        const Pair<int, Tracked> q{ 1, Tracked(3) };
        CHECK(!(p == q) && p != q);
        b.v = 3;
        CHECK(p == q && g_live == 2);
    }
    {
        // 사전 순
        const Pair<int, int> p{ 1, 2 }, q{ 1, 3 }, r{ 0, 9 };
        CHECK(p < q && !(q < p) && r < p && !(p < r) && !(p < p));
    }
    {
        Pair<String, TrackedU> s{ String("a heap string longer than fifteen"), TrackedU(5) };
        const long c0 = TrackedU::clones;
        Pair<String, TrackedU> sc = s.clone();
        CHECK(TrackedU::clones - c0 == 1 && sc.first == s.first.view() && sc.first.data() != s.first.data() && sc.second.v == 5);
        Pair<String, TrackedU> moved = static_cast<Pair<String, TrackedU>&&>(s);
        CHECK(s.first.empty() && moved.second.v == 5 && g_live == 3);
    }
    auto deduced = Pair{ 3, 4.0 };   // 추론 안내(집합체라 중괄호)
    static_assert(std::is_same_v<decltype(deduced), Pair<int, double>>, "Pair 추론");
    CHECK(deduced.first == 3);
}
