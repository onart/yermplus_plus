// Array·Array<T, Grow::FIXED>·InlineArray·DeepCopyArray·CowArray(yr_array.h·yr_cow.h) 시험 — 거울은 std::vector<int>.

#include "test_common.h"

#include <type_traits>
#include <vector>

#include "../../../src/core/yr_array.h"
#include "../../../src/core/yr_log.h"
#include "../../../src/core/yr_string.h"

using namespace yr;

namespace {

    template<class T> T mk(int x) { return T(x); }

    template<class A>
    bool same(const A& a, const std::vector<int>& r) {
        if (a.size() != r.size()) { return false; }
        if (size_t(a.end() - a.begin()) != r.size()) { return false; }
        for (size_t i = 0; i < r.size(); ++i) {
            if (valOf(a[i]) != r[i]) { return false; }
        }
        if (!r.empty() && (valOf(a.front()) != r.front() || valOf(a.back()) != r.back())) { return false; }
        return true;
    }

    /// 무작위 연산 줄. limit 은 용량 한도(0 이면 늘어나는 배열 — FIXED·InlineArray 는 그 용량, 넘는 연산은 고르지 않음).
    template<class A, class T>
    void arrayRandom(A& a, uint64_t seed, int steps, size_t limit) {
        constexpr bool TR = std::is_same_v<T, Tracked>;
        const long live0 = g_live - (TR ? long(a.size()) : 0);
        std::vector<int> r;
        for (const T& e : a) { r.push_back(valOf(e)); }
        Rng rng(seed);
        for (int s = 0; s < steps; ++s) {
            const uint32_t op = rng.below(18);
            const int x = int(rng.below(1000));
            const size_t n = r.size();
            const bool room = limit == 0 || n < limit;
            switch (op) {
            case 0:
                if (room) {
                    const T t = mk<T>(x);
                    a.pushBack(t);
                    r.push_back(x);
                }
                break;
            case 1:
                if (room) {
                    a.pushBack(mk<T>(x));
                    r.push_back(x);
                }
                break;
            case 2:
                if (room) {
                    a.emplaceBack(x);
                    r.push_back(x);
                }
                break;
            case 3:
                if (n) {
                    a.popBack();
                    r.pop_back();
                }
                break;
            case 4:
                if (room) {
                    const size_t p = rng.below(uint32_t(n + 1));
                    T* at = a.insert(a.begin() + p, mk<T>(x));
                    CHECK_STEP(s, op, at == a.begin() + p && valOf(*at) == x);
                    r.insert(r.begin() + ptrdiff_t(p), x);
                }
                break;
            case 5: {
                // 범위 넣기(배열 밖 버퍼에서, 0~3 개)
                const size_t k = rng.below(4);
                if (limit == 0 || n + k <= limit) {
                    const T buf[3] = { mk<T>(x), mk<T>(x + 1), mk<T>(x + 2) };
                    const size_t p = rng.below(uint32_t(n + 1));
                    T* at = a.insert(a.begin() + p, buf, buf + k);
                    CHECK_STEP(s, op, at == a.begin() + p);
                    for (size_t i = 0; i < k; ++i) { r.insert(r.begin() + ptrdiff_t(p + i), x + int(i)); }
                }
                break;
            }
            case 6:
                if (n) {
                    const size_t p = rng.below(uint32_t(n));
                    T* next = a.erase(a.begin() + p);
                    CHECK_STEP(s, op, next == a.begin() + p);
                    r.erase(r.begin() + ptrdiff_t(p));
                }
                break;
            case 7: {
                const size_t p = rng.below(uint32_t(n + 1));
                const size_t k = rng.below(uint32_t(n - p + 1));
                T* next = a.erase(a.begin() + p, a.begin() + p + k);
                CHECK_STEP(s, op, next == a.begin() + p);
                r.erase(r.begin() + ptrdiff_t(p), r.begin() + ptrdiff_t(p + k));
                break;
            }
            case 8: {
                size_t m = rng.below(uint32_t(n + 7));
                if (limit && m > limit) { m = limit; }
                a.resize(m);
                r.resize(m, 0);
                break;
            }
            case 9: {
                size_t m = rng.below(uint32_t(n + 7));
                if (limit && m > limit) { m = limit; }
                a.resize(m, mk<T>(x));
                r.resize(m, x);
                break;
            }
            case 10: {
                const size_t m = limit ? rng.below(uint32_t(limit + 1)) : rng.below(uint32_t(n + 20));
                const size_t c0 = a.capacity();
                a.reserve(m);
                CHECK_STEP(s, op, a.capacity() >= m && a.capacity() >= c0);
                if (limit == 0 && m > c0) { CHECK_STEP(s, op, a.capacity() == m); }   // 늘어나는 배열의 reserve 는 정확히 m
                break;
            }
            case 11:
                if (rng.below(30) == 0) {
                    a.clear();
                    r.clear();
                }
                break;
            case 12: {
                A b = a.clone();
                CHECK_STEP(s, op, same(b, r));
                CHECK_STEP(s, op, n == 0 || b.data() != a.data());
                a = static_cast<A&&>(b);
                CHECK_STEP(s, op, b.empty());
                break;
            }
            case 13: {
                A c(static_cast<A&&>(a));
                CHECK_STEP(s, op, a.empty());   // 이동된 쪽은 빈 배열
                CHECK_STEP(s, op, same(c, r));
                a = static_cast<A&&>(c);
                break;
            }
            case 14:
                // 자기 원소 넣기(자라도 안전해야 함)
                if (n && room) {
                    const size_t p = rng.below(uint32_t(n));
                    a.pushBack(a[p]);
                    r.push_back(r[p]);
                }
                break;
            case 15: {
                size_t k = rng.below(9);
                if (limit && k > limit) { k = limit; }
                a.assign(k, mk<T>(x));
                r.assign(k, x);
                break;
            }
            case 16: {
                size_t k = rng.below(4);
                if (limit && k > limit) { k = limit; }
                const T buf[3] = { mk<T>(x), mk<T>(x + 7), mk<T>(x + 9) };
                a.assign(buf, k);
                r.assign({ x, x + 7, x + 9 });
                r.resize(k);
                break;
            }
            case 17:
                if (n) {
                    const size_t p = rng.below(uint32_t(n));
                    a[p] = mk<T>(x);
                    r[p] = x;
                }
                break;
            default: break;
            }
            CHECK_STEP(s, op, same(a, r));
            CHECK_STEP(s, op, a.capacity() >= a.size());
            if (limit) { CHECK_STEP(s, op, a.size() <= limit); }
            CHECK_STEP(s, op, g_live - live0 == (TR ? long(r.size()) : 0));
        }
    }

    void edges() {
        // 빈 배열: 할당 없음
        {
            Array<int> e;
            CHECK(e.empty() && e.size() == 0 && e.capacity() == 0 && e.data() == nullptr && e.begin() == e.end());
            e.clear();
            Array<int> c = e.clone();
            CHECK(c.empty() && c.capacity() == 0);
            Array<int> m(static_cast<Array<int>&&>(e));
            CHECK(m.empty() && e.empty());
            CHECK(e == m);
            e.erase(e.begin(), e.end());
            CHECK(e.empty());
            int* at = e.insert(e.begin(), static_cast<const int*>(nullptr), static_cast<const int*>(nullptr));
            CHECK(at == e.begin() && e.empty());
        }
        // 처음 자리 max(4, 16 바이트분), 그 뒤 ×2
        {
            Array<int> g;
            g.pushBack(1);
            CHECK(g.capacity() == 4);
            for (int i = 0; i < 4; ++i) { g.pushBack(i); }
            CHECK(g.capacity() == 8 && g.size() == 5);
            Array<char> c;
            c.pushBack('a');
            CHECK(c.capacity() == 16);
            Array<uint64_t> u;
            u.pushBack(1);
            CHECK(u.capacity() == 4);
        }
        // reserve 는 정확히, 그 뒤 자람은 ×2, 더 작은 reserve 는 그대로
        {
            Array<Tracked> r;
            r.reserve(10);
            CHECK(r.capacity() == 10 && r.empty() && g_live == 0);
            for (int i = 0; i < 10; ++i) { r.emplaceBack(i); }
            const Tracked* p0 = r.data();
            CHECK(r.capacity() == 10 && r.data() == p0);
            r.emplaceBack(10);
            CHECK(r.capacity() == 20 && r.size() == 11 && g_live == 11);
            r.reserve(3);
            CHECK(r.capacity() == 20);
            for (int i = 0; i < 11; ++i) { CHECK(r[size_t(i)].v == i); }
        }
        CHECK(g_live == 0);
        // 원소 하나
        {
            Array<Tracked> one;
            one.emplaceBack(7);
            CHECK(one.size() == 1 && one.front().v == 7 && one.back().v == 7 && &one.front() == &one.back());
            one.pushBack(one[0]);   // 자람 경계(용량 4)는 아니지만 자기 원소
            CHECK(one.size() == 2 && one[1].v == 7);
            one.erase(one.begin());
            CHECK(one.size() == 1 && one[0].v == 7 && g_live == 1);
            one.popBack();
            CHECK(one.empty() && g_live == 0);
        }
        // 자기 원소 넣기가 자람과 겹칠 때(용량이 꽉 찬 채로)
        {
            Array<Tracked> f;
            for (int i = 0; i < 4; ++i) { f.emplaceBack(i + 100); }
            CHECK(f.size() == f.capacity());
            f.pushBack(f[0]);
            CHECK(f.size() == 5 && f[4].v == 100 && f[0].v == 100);
            f.insert(f.begin() + 2, f[4]);
            CHECK(f.size() == 6 && f[2].v == 100 && f[5].v == 100);
            f.resize(f.capacity());
            f.resize(f.size() + 1, f[1]);
            CHECK(f.back().v == 101);
        }
        CHECK(g_live == 0);
        // 자기 이동 대입: 그대로
        {
            Array<Tracked> s;
            for (int i = 0; i < 5; ++i) { s.emplaceBack(i); }
            Array<Tracked>& alias = s;
            s = static_cast<Array<Tracked>&&>(alias);
            CHECK(s.size() == 5 && s[4].v == 4 && g_live == 5);
            InlineArray<Tracked, 8> in;
            in.emplaceBack(3);
            InlineArray<Tracked, 8>& inAlias = in;
            in = static_cast<InlineArray<Tracked, 8>&&>(inAlias);
            CHECK(in.size() == 1 && in[0].v == 3);
        }
        CHECK(g_live == 0);
        // 생성자들
        {
            Array<int> z(5);
            CHECK(z.size() == 5 && z[0] == 0 && z[4] == 0);
            Array<Tracked> d(3);
            CHECK(d.size() == 3 && d[2].v == 0 && g_live == 3);
            Array<Tracked> v(4, Tracked(9));
            CHECK(v.size() == 4 && v[3].v == 9 && g_live == 7);
            const int raw[3] = { 1, 2, 3 };
            Array<int> p(raw, 3);
            CHECK(p.size() == 3 && p[2] == 3);
            Array<int> il{ 4, 5, 6 };
            CHECK(il.size() == 3 && il[0] == 4);
            il = { 7 };
            CHECK(il.size() == 1 && il[0] == 7);
            Array<String> ss{ "a", "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbb" };
            Array<String> sc = ss.clone();
            CHECK(sc.size() == 2 && sc[1] == ss[1] && sc[1].data() != ss[1].data());
            CHECK(p == Array<int>(raw, 3) && p != il);
        }
        CHECK(g_live == 0);
        // clone() 이 원소의 clone() 을 씀(이동만 되는 원소)
        {
            Array<TrackedU> u;
            for (int i = 0; i < 6; ++i) { u.emplaceBack(i); }
            const long c0 = TrackedU::clones;
            Array<TrackedU> c = u.clone();
            CHECK(TrackedU::clones - c0 == 6 && c.size() == 6 && c[5].v == 5 && g_live == 12);
            u.erase(u.begin() + 1, u.begin() + 4);
            CHECK(u.size() == 3 && u[0].v == 0 && u[1].v == 4 && u[2].v == 5 && g_live == 9);
            u.insert(u.begin(), TrackedU(42));
            CHECK(u.size() == 4 && u[0].v == 42 && u[1].v == 0);
        }
        CHECK(g_live == 0);
        // swap
        {
            Array<Tracked> a, b;
            a.emplaceBack(1);
            for (int i = 0; i < 9; ++i) { b.emplaceBack(i); }
            a.swap(b);
            CHECK(a.size() == 9 && b.size() == 1 && b[0].v == 1 && a[8].v == 8);
        }
        CHECK(g_live == 0);
        // 용량 고정: 넘치면 알림 + false(넣지 않음), 원소 자리 그대로
        {
            Array<Tracked, Grow::FIXED> f;
            CHECK(f.reserve(3));
            const Tracked* p0 = f.data();
            CHECK(f.pushBack(Tracked(1)) && f.emplaceBack(2) && f.pushBack(Tracked(3)));
            const uint32_t a0 = debugAlertCount();
            CHECK(!f.pushBack(Tracked(4)));
            CHECK(!f.emplaceBack(5));
            CHECK(f.insert(f.begin(), Tracked(6)) == nullptr);
            CHECK(!f.reserve(10));
            CHECK(!f.resize(4));
            CHECK(debugAlertCount() - a0 == 5);
            CHECK(f.size() == 3 && f.capacity() == 3 && f.data() == p0 && f[0].v == 1 && f[2].v == 3 && g_live == 3);
            CHECK(f.reserve(2));   // 이미 있는 용량 이하는 성공
            Array<Tracked, Grow::FIXED> fc = f.clone();
            CHECK(fc.capacity() == 3 && fc.size() == 3 && fc[1].v == 2);
            // 처음 reserve 없이 넣으면 넘침
            Array<int, Grow::FIXED> none;
            const uint32_t a1 = debugAlertCount();
            CHECK(!none.pushBack(1));
            CHECK(debugAlertCount() - a1 == 1 && none.empty());
            Array<int, Grow::FIXED> sized(4);
            CHECK(sized.size() == 4 && sized.capacity() == 4);
        }
        CHECK(g_live == 0);
        // 인라인 배열: 넘침·이동(원소를 하나씩 옮기고 원본은 빔)
        {
            InlineArray<Tracked, 4> in;
            for (int i = 0; i < 4; ++i) { CHECK(in.emplaceBack(i)); }
            const uint32_t a0 = debugAlertCount();
            CHECK(!in.pushBack(Tracked(9)));
            CHECK(debugAlertCount() - a0 == 1 && in.size() == 4 && g_live == 4);
            InlineArray<Tracked, 4> m(static_cast<InlineArray<Tracked, 4>&&>(in));
            CHECK(in.empty() && m.size() == 4 && m[3].v == 3 && g_live == 4);
            InlineArray<Tracked, 4> c = m.clone();
            CHECK(c.size() == 4 && c[0].v == 0 && g_live == 8);
            c = static_cast<InlineArray<Tracked, 4>&&>(in);
            CHECK(c.empty() && g_live == 4);
        }
        CHECK(g_live == 0);
        // 깊은 복사 판
        {
            DeepCopyArray<Tracked> d;
            for (int i = 0; i < 5; ++i) { d.emplaceBack(i); }
            DeepCopyArray<Tracked> e(d);
            CHECK(e.size() == 5 && e.data() != d.data() && g_live == 10);
            e[0].v = 99;
            CHECK(d[0].v == 0);
            DeepCopyArray<Tracked> f;
            f.emplaceBack(1);
            f = d;
            CHECK(f.size() == 5 && f[4].v == 4 && g_live == 15);
            DeepCopyArray<Tracked>& alias = f;
            f = alias;   // 자기 복사 대입: 그대로
            CHECK(f.size() == 5 && f[4].v == 4 && g_live == 15);
            DeepCopyArray<TrackedU> du;
            du.emplaceBack(3);
            const long c0 = TrackedU::clones;
            DeepCopyArray<TrackedU> du2 = du;
            CHECK(TrackedU::clones - c0 == 1 && du2[0].v == 3);
            DeepCopyArray<Tracked> moved(static_cast<DeepCopyArray<Tracked>&&>(d));
            CHECK(d.empty() && moved.size() == 5);
        }
        CHECK(g_live == 0);
    }

    /// CowArray: 복사는 공유(참조 수 올림), edit() 가 공유 중이면 떼어 냄. 손잡이 4 개로 무작위.
    void cowTests() {
        {
            CowArray<Tracked> a;
            CHECK(a.empty() && a.useCount() == 0 && a.begin() == a.end());
            CowArray<Tracked> b(a);
            CHECK(b.useCount() == 0);
            a.edit()->emplaceBack(1);
            a.edit()->emplaceBack(2);
            CHECK(a.useCount() == 1 && a.size() == 2 && a[1].v == 2);
            CowArray<Tracked> c(a);
            CHECK(a.useCount() == 2 && c.useCount() == 2 && c->data() == a->data() && g_live == 2);
            const Tracked* p = a->data();
            c.edit()->emplaceBack(3);
            CHECK(a.useCount() == 1 && c.useCount() == 1 && a->data() == p && c->data() != p);
            CHECK(a.size() == 2 && c.size() == 3 && g_live == 5);
            // 혼자 쥐면 edit() 은 복사하지 않음
            const Tracked* q = c->data();
            c.edit()->operator[](0).v = 10;
            CHECK(c->data() == q && c[0].v == 10 && a[0].v == 1);
            // 자기 복사 대입·같은 할당끼리 대입
            CowArray<Tracked>& alias = a;
            a = alias;
            CHECK(a.useCount() == 1 && a.size() == 2);
            CowArray<Tracked> d(a);
            d = a;
            CHECK(a.useCount() == 2 && d->data() == a->data());
            // 이동: 참조 수 그대로, 원본은 빔
            CowArray<Tracked> e(static_cast<CowArray<Tracked>&&>(d));
            CHECK(d.empty() && d.useCount() == 0 && e.useCount() == 2);
            e = static_cast<CowArray<Tracked>&&>(c);
            CHECK(c.empty() && e.useCount() == 1 && e.size() == 3 && a.useCount() == 1 && g_live == 5);
            e.swap(a);
            CHECK(e.size() == 2 && a.size() == 3);
        }
        CHECK(g_live == 0);
        // 무작위: 손잡이 4 개 사이 복사·이동·쓰기
        {
            constexpr int H = 4;
            CowArray<Tracked> h[H];
            std::vector<int> r[H];
            Rng rng(0xC0FFEEull);
            for (int s = 0; s < 6000; ++s) {
                const uint32_t op = rng.below(9);
                const int i = int(rng.below(H)), j = int(rng.below(H));
                const int x = int(rng.below(1000));
                switch (op) {
                case 0:
                    h[i] = h[j];
                    r[i] = r[j];
                    break;
                case 1: {
                    h[i] = static_cast<CowArray<Tracked>&&>(h[j]);
                    if (i != j) {
                        r[i] = r[j];
                        r[j].clear();
                        CHECK_STEP(s, op, h[j].empty() && h[j].useCount() == 0);
                    }
                    break;
                }
                case 2:
                case 3:
                    h[i].edit()->emplaceBack(x);
                    r[i].push_back(x);
                    break;
                case 4:
                    if (!r[i].empty()) {
                        h[i].edit()->popBack();
                        r[i].pop_back();
                    }
                    break;
                case 5:
                    if (!r[i].empty()) {
                        const size_t p = rng.below(uint32_t(r[i].size()));
                        (*h[i].edit())[p].v = x;
                        r[i][p] = x;
                    }
                    break;
                case 6: {
                    const bool shared = h[i].useCount() > 1;
                    const Tracked* before = h[i]->data();
                    h[i].edit();
                    if (!shared) { CHECK_STEP(s, op, h[i]->data() == before); }
                    else {
                        // 떼어 냄: 새 할당(참조 수 1). 빈 배열을 떼면 할당이 없음(참조 수 0)
                        CHECK_STEP(s, op, (h[i].useCount() == 1 || (h[i].empty() && h[i].useCount() == 0)) && h[i]->data() != before);
                    }
                    break;
                }
                case 7:
                    h[i].swap(h[j]);
                    r[i].swap(r[j]);
                    break;
                case 8:
                    if (rng.below(8) == 0) {
                        h[i].edit()->clear();
                        r[i].clear();
                    }
                    break;
                default: break;
                }
                // 내용·참조 수·산 원소 수(서로 다른 할당의 원소 합)
                long live = 0;
                for (int k = 0; k < H; ++k) {
                    CHECK_STEP(s, op, same(*h[k], r[k]));
                    const Tracked* dk = h[k]->data();
                    uint32_t owners = 0;
                    bool first = true;
                    for (int m = 0; m < H; ++m) {
                        if (dk && h[m]->data() == dk) {
                            ++owners;
                            if (m < k) { first = false; }
                        }
                    }
                    if (dk) {
                        CHECK_STEP(s, op, h[k].useCount() == owners);
                        if (first) { live += long(h[k].size()); }
                    }
                }
                CHECK_STEP(s, op, g_live == live);
            }
        }
        CHECK(g_live == 0);
    }
}

void testArray() {
    {
        Array<int> a;
        arrayRandom<Array<int>, int>(a, 1, 20000, 0);
    }
    {
        Array<Tracked> a;
        arrayRandom<Array<Tracked>, Tracked>(a, 2, 20000, 0);
    }
    CHECK(g_live == 0);
    {
        Array<Tracked, Grow::FIXED> f;
        f.reserve(40);
        arrayRandom<Array<Tracked, Grow::FIXED>, Tracked>(f, 3, 8000, 40);
        CHECK(f.capacity() == 40);
    }
    {
        InlineArray<Tracked, 24> in;
        arrayRandom<InlineArray<Tracked, 24>, Tracked>(in, 4, 8000, 24);
    }
    {
        InlineArray<int, 24> in;
        arrayRandom<InlineArray<int, 24>, int>(in, 5, 8000, 24);
    }
    {
        DeepCopyArray<Tracked> d;
        arrayRandom<DeepCopyArray<Tracked>, Tracked>(d, 6, 5000, 0);
    }
    CHECK(g_live == 0);
    edges();
    cowTests();
}
