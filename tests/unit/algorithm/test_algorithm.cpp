// yr_algorithm.h(spec-24 SD, 노드 ALGORITHM) CPU 단위 시험. tests/unit/algorithm/build.bat 이 MSVC 로 직접 빌드합니다.
//   값: min·max(둘·{…})·clamp — 같으면 앞의 것(돌려준 참조의 주소로 봄).
//   찾기·고치기: find·findIf·lowerBound·upperBound·removeIf·unique·fill·equal — 손으로 쓴 선형 기준과 견줌.
//   힙: pushHeap 으로 쌓은 뒤 힙 성질, popHeap 을 거듭하면 오름차순.
//   정렬: sort·stableSort·nthElement·detail::heapSort — 손으로 쓴 삽입 정렬 기준과 견줌. stableSort 는 같은 키의 차례 유지,
//         비교자를 준 정렬(내림차순·구조체 키), 이동만 되는 타입(힙 메모리를 쥔 것 — ASan 이 새는 것·이중 해제를 봄).
// 배열은 씨앗을 정한 난수로: 빈 것·하나·중복 많음·이미 정렬·거꾸로·모두 같음·산 모양, 길이는 16·32 경계 둘레와 큰 것.
// <algorithm> 은 쓰지 않습니다(기준은 모두 이 파일의 고리).

#include "yr_algorithm.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

// ---------------------------------------------------------------- 시험 틀

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

// 씨앗을 정한 xorshift64(실행마다 같은 배열)
static uint64_t g_rng = 0x9E3779B97F4A7C15ull;
static uint32_t rnd() {
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return uint32_t(g_rng >> 32);
}

// 키와 원래 자리(안정성 확인용). 비교는 키만.
struct Item {
    int key;
    int seq;
};
static bool operator<(const Item& a, const Item& b) { return a.key < b.key; }

// 이동만 되는 타입(힙 메모리 하나를 쥠)
struct Boxed {
    int* p = nullptr;
    Boxed() = default;
    explicit Boxed(int v) : p(new int(v)) {}
    Boxed(Boxed&& o) noexcept : p(o.p) { o.p = nullptr; }
    Boxed& operator=(Boxed&& o) noexcept {
        if (this != &o) {
            delete p;
            p = o.p;
            o.p = nullptr;
        }
        return *this;
    }
    Boxed(const Boxed&) = delete;
    Boxed& operator=(const Boxed&) = delete;
    ~Boxed() { delete p; }
};
static bool operator<(const Boxed& a, const Boxed& b) { return *a.p < *b.p; }

// ---------------------------------------------------------------- 기준(손으로 쓴 것)

// 안정 삽입 정렬(comp(a, b) = a 가 b 보다 앞)
template<class T, class C>
static void refSort(T* a, int n, C comp) {
    for (int i = 1; i < n; ++i) {
        T v = a[i];
        int j = i;
        for (; j > 0 && comp(v, a[j - 1]); --j) { a[j] = a[j - 1]; }
        a[j] = v;
    }
}
static bool lessInt(int a, int b) { return a < b; }
static bool greaterInt(int a, int b) { return a > b; }

// ---------------------------------------------------------------- 배열 만들기

enum Pattern { P_RANDOM, P_DUPS, P_SORTED, P_REVERSED, P_EQUAL, P_ORGAN, P_COUNT };
static const char* const PATTERN_NAME[P_COUNT] = { "random", "dups", "sorted", "reversed", "equal", "organ" };
static const int SIZES[] = { 0, 1, 2, 3, 5, 15, 16, 17, 31, 32, 33, 63, 64, 65, 100, 257, 1000, 2500 };
static const int MAXN = 2500;

static void makeKeys(int* out, int n, Pattern p) {
    for (int i = 0; i < n; ++i) {
        switch (p) {
        case P_RANDOM: out[i] = int(rnd() % 100000u) - 50000; break;
        case P_DUPS: out[i] = int(rnd() % 5u); break;
        case P_SORTED: out[i] = i / 3; break;
        case P_REVERSED: out[i] = n - i; break;
        case P_EQUAL: out[i] = 7; break;
        case P_ORGAN: out[i] = i < n / 2 ? i : n - i; break;
        default: out[i] = 0; break;
        }
    }
}

static int g_keys[MAXN], g_a[MAXN], g_ref[MAXN];
static Item g_ia[MAXN], g_iref[MAXN];

// ---------------------------------------------------------------- 값

static void testValue() {
    int a = 1, b = 1, c = 2;
    CHECK(&yr::min(a, b) == &a);   // 같으면 앞의 것
    CHECK(&yr::max(a, b) == &a);
    CHECK(&yr::min(a, c) == &a);
    CHECK(&yr::min(c, a) == &a);
    CHECK(&yr::max(a, c) == &c);
    CHECK(&yr::max(c, a) == &c);
    CHECK(yr::min({ 3, 1, 4, 1, 5 }) == 1);
    CHECK(yr::max({ 3, 1, 4, 1, 5 }) == 5);
    CHECK(yr::min({ 42 }) == 42);
    CHECK(yr::max({ -42 }) == -42);
    // 목록의 같은 것은 앞의 것(키만 견주는 Item 의 seq 로 봄)
    CHECK(yr::min({ Item{ 2, 0 }, Item{ 1, 1 }, Item{ 1, 2 } }).seq == 1);
    CHECK(yr::max({ Item{ 2, 0 }, Item{ 1, 1 }, Item{ 2, 2 } }).seq == 0);
    static_assert(yr::min(3, 4) == 3 && yr::max(3, 4) == 4, "constexpr min/max");
    static_assert(yr::clamp(5, 0, 3) == 3 && yr::clamp(-1, 0, 3) == 0 && yr::clamp(2, 0, 3) == 2, "constexpr clamp");
    int lo = 0, hi = 10;
    int v1 = -5, v2 = 15, v3 = 10, v4 = 0, v5 = 4;
    CHECK(&yr::clamp(v1, lo, hi) == &lo);
    CHECK(&yr::clamp(v2, lo, hi) == &hi);
    CHECK(&yr::clamp(v3, lo, hi) == &v3);   // 경계와 같으면 v 그대로
    CHECK(&yr::clamp(v4, lo, hi) == &v4);
    CHECK(&yr::clamp(v5, lo, hi) == &v5);
    for (int i = 0; i < 1000; ++i) {
        const int x = int(rnd() % 2001u) - 1000, y = int(rnd() % 2001u) - 1000;
        CHECK(yr::min(x, y) == (y < x ? y : x));
        CHECK(yr::max(x, y) == (x < y ? y : x));
        const int l = x < y ? x : y, h = x < y ? y : x, v = int(rnd() % 3001u) - 1500;
        CHECK(yr::clamp(v, l, h) == (v < l ? l : (v > h ? h : v)));
    }
}

// ---------------------------------------------------------------- 찾기·고치기

static void testFindModify() {
    for (int p = 0; p < P_COUNT; ++p) {
        for (int n : SIZES) {
            makeKeys(g_keys, n, Pattern(p));
            // find·findIf: 기준은 처음 맞는 자리
            for (int t = 0; t < 8; ++t) {
                const int v = n ? (t < 4 ? g_keys[rnd() % unsigned(n)] : int(rnd() % 7u)) : 1;
                int want = n;
                for (int i = 0; i < n; ++i) { if (g_keys[i] == v) { want = i; break; } }
                CHECK(yr::find(g_keys, g_keys + n, v) - g_keys == want);
                int wantIf = n;
                for (int i = 0; i < n; ++i) { if (g_keys[i] > v) { wantIf = i; break; } }
                CHECK(yr::findIf(g_keys, g_keys + n, [v](int e) { return e > v; }) - g_keys == wantIf);
            }
            // removeIf: 기준은 남길 것을 차례대로 모은 것
            for (int i = 0; i < n; ++i) { g_a[i] = g_keys[i]; }
            int m = 0;
            for (int i = 0; i < n; ++i) { if (g_keys[i] % 2 == 0) { g_ref[m++] = g_keys[i]; } }
            int* e = yr::removeIf(g_a, g_a + n, [](int x) { return x % 2 != 0; });
            CHECK(e - g_a == m);
            CHECK(yr::equal(g_a, g_a + m, g_ref));
            // 모두 지우기·아무것도 안 지우기
            for (int i = 0; i < n; ++i) { g_a[i] = g_keys[i]; }
            CHECK(yr::removeIf(g_a, g_a + n, [](int) { return true; }) == g_a);
            CHECK(yr::removeIf(g_a, g_a + n, [](int) { return false; }) == g_a + n);
            CHECK(yr::equal(g_a, g_a + n, g_keys));
            // unique: 기준은 이웃이 다를 때만 담은 것
            for (int i = 0; i < n; ++i) { g_a[i] = g_keys[i]; }
            m = 0;
            for (int i = 0; i < n; ++i) { if (i == 0 || g_keys[i] != g_keys[i - 1]) { g_ref[m++] = g_keys[i]; } }
            e = yr::unique(g_a, g_a + n);
            CHECK(e - g_a == m);
            CHECK(yr::equal(g_a, g_a + m, g_ref));
            // fill
            yr::fill(g_a, g_a + n, -3);
            bool allFilled = true;
            for (int i = 0; i < n; ++i) { allFilled = allFilled && g_a[i] == -3; }
            CHECK(allFilled);
            // equal: 같은 것·한 자리 다른 것
            for (int i = 0; i < n; ++i) { g_a[i] = g_keys[i]; }
            CHECK(yr::equal(g_a, g_a + n, g_keys));
            if (n) {
                const int k = int(rnd() % unsigned(n));
                g_a[k] += 1;
                CHECK(!yr::equal(g_a, g_a + n, g_keys));
            }
        }
    }
}

static void testBounds() {
    for (int p = 0; p < P_COUNT; ++p) {
        for (int n : SIZES) {
            makeKeys(g_a, n, Pattern(p));
            refSort(g_a, n, lessInt);
            const int lo = n ? g_a[0] - 2 : -2, hi = n ? g_a[n - 1] + 2 : 2;
            const int span = hi - lo + 1;
            const int tries = span < 64 ? span : 64;
            for (int t = 0; t < tries; ++t) {
                const int v = span < 64 ? lo + t : (t < 32 && n ? g_a[rnd() % unsigned(n)] : lo + int(rnd() % unsigned(span)));
                int wantL = n, wantU = n;
                for (int i = 0; i < n; ++i) { if (!(g_a[i] < v)) { wantL = i; break; } }
                for (int i = 0; i < n; ++i) { if (v < g_a[i]) { wantU = i; break; } }
                CHECK(yr::lowerBound(g_a, g_a + n, v) - g_a == wantL);
                CHECK(yr::upperBound(g_a, g_a + n, v) - g_a == wantU);
            }
            // 비교자를 준 것: 내림차순 배열에서 greater
            for (int i = 0; i < n / 2; ++i) { const int t = g_a[i]; g_a[i] = g_a[n - 1 - i]; g_a[n - 1 - i] = t; }
            for (int t = 0; t < tries; ++t) {
                const int v = lo + int(rnd() % unsigned(span));
                int wantL = n, wantU = n;
                for (int i = 0; i < n; ++i) { if (!(g_a[i] > v)) { wantL = i; break; } }
                for (int i = 0; i < n; ++i) { if (v > g_a[i]) { wantU = i; break; } }
                CHECK(yr::lowerBound(g_a, g_a + n, v, greaterInt) - g_a == wantL);
                CHECK(yr::upperBound(g_a, g_a + n, v, greaterInt) - g_a == wantU);
            }
        }
    }
}

// ---------------------------------------------------------------- 힙

static void testHeap() {
    for (int p = 0; p < P_COUNT; ++p) {
        for (int n : SIZES) {
            makeKeys(g_keys, n, Pattern(p));
            for (int i = 0; i < n; ++i) {
                g_a[i] = g_keys[i];
                yr::pushHeap(g_a, g_a + i + 1);
            }
            bool heapOk = true;
            for (int i = 1; i < n; ++i) { heapOk = heapOk && !(g_a[(i - 1) / 2] < g_a[i]); }
            CHECK(heapOk);
            for (int i = n; i > 1; --i) { yr::popHeap(g_a, g_a + i); }
            for (int i = 0; i < n; ++i) { g_ref[i] = g_keys[i]; }
            refSort(g_ref, n, lessInt);
            CHECK(yr::equal(g_a, g_a + n, g_ref));
        }
    }
}

// ---------------------------------------------------------------- 정렬

static void testSort() {
    for (int p = 0; p < P_COUNT; ++p) {
        for (int n : SIZES) {
            makeKeys(g_keys, n, Pattern(p));
            for (int i = 0; i < n; ++i) { g_ref[i] = g_keys[i]; }
            refSort(g_ref, n, lessInt);

            for (int i = 0; i < n; ++i) { g_a[i] = g_keys[i]; }
            yr::sort(g_a, g_a + n);
            if (!yr::equal(g_a, g_a + n, g_ref)) { std::printf("  sort %s n=%d\n", PATTERN_NAME[p], n); }
            CHECK(yr::equal(g_a, g_a + n, g_ref));

            for (int i = 0; i < n; ++i) { g_a[i] = g_keys[i]; }
            yr::stableSort(g_a, g_a + n);
            CHECK(yr::equal(g_a, g_a + n, g_ref));

            for (int i = 0; i < n; ++i) { g_a[i] = g_keys[i]; }
            yr::detail::AlgoLess less;
            if (n) { yr::detail::heapSort(g_a, g_a + n, less); }
            CHECK(yr::equal(g_a, g_a + n, g_ref));

            // 비교자: 내림차순
            for (int i = 0; i < n; ++i) { g_ref[i] = g_keys[i]; }
            refSort(g_ref, n, greaterInt);
            for (int i = 0; i < n; ++i) { g_a[i] = g_keys[i]; }
            yr::sort(g_a, g_a + n, greaterInt);
            CHECK(yr::equal(g_a, g_a + n, g_ref));
            for (int i = 0; i < n; ++i) { g_a[i] = g_keys[i]; }
            yr::stableSort(g_a, g_a + n, [](int a, int b) { return a > b; });
            CHECK(yr::equal(g_a, g_a + n, g_ref));

            // 구조체 키: stableSort 는 같은 키의 seq 차례까지 기준(안정 삽입 정렬)과 같아야 함
            for (int i = 0; i < n; ++i) { g_ia[i] = Item{ g_keys[i], i }; g_iref[i] = g_ia[i]; }
            refSort(g_iref, n, [](const Item& a, const Item& b) { return a.key < b.key; });
            yr::stableSort(g_ia, g_ia + n);
            bool same = true;
            for (int i = 0; i < n; ++i) { same = same && g_ia[i].key == g_iref[i].key && g_ia[i].seq == g_iref[i].seq; }
            if (!same) { std::printf("  stableSort %s n=%d\n", PATTERN_NAME[p], n); }
            CHECK(same);
            // 내림차순 키 비교자로도 안정
            for (int i = 0; i < n; ++i) { g_ia[i] = Item{ g_keys[i], i }; g_iref[i] = g_ia[i]; }
            auto byKeyDesc = [](const Item& a, const Item& b) { return a.key > b.key; };
            refSort(g_iref, n, byKeyDesc);
            yr::stableSort(g_ia, g_ia + n, byKeyDesc);
            same = true;
            for (int i = 0; i < n; ++i) { same = same && g_ia[i].key == g_iref[i].key && g_ia[i].seq == g_iref[i].seq; }
            CHECK(same);
            // sort 는 안정이 아니어도 키 차례와 seq 묶음(순열)은 맞아야 함
            for (int i = 0; i < n; ++i) { g_ia[i] = Item{ g_keys[i], i }; }
            yr::sort(g_ia, g_ia + n, [](const Item& a, const Item& b) { return a.key < b.key; });
            bool ordered = true;
            for (int i = 1; i < n; ++i) { ordered = ordered && !(g_ia[i].key < g_ia[i - 1].key); }
            CHECK(ordered);
            static bool seen[MAXN];
            for (int i = 0; i < n; ++i) { seen[i] = false; }
            bool perm = true;
            for (int i = 0; i < n; ++i) {
                const int s = g_ia[i].seq;
                perm = perm && s >= 0 && s < n && !seen[s] && g_ia[i].key == g_keys[s];
                if (s >= 0 && s < n) { seen[s] = true; }
            }
            CHECK(perm);

            // nthElement: nth 자리 = 정렬했을 때의 것, 앞은 ≤, 뒤는 ≥
            if (n) {
                for (int i = 0; i < n; ++i) { g_ref[i] = g_keys[i]; }
                refSort(g_ref, n, lessInt);
                const int picks[3] = { 0, n / 2, n - 1 };
                for (int k : picks) {
                    for (int i = 0; i < n; ++i) { g_a[i] = g_keys[i]; }
                    yr::nthElement(g_a, g_a + k, g_a + n);
                    CHECK(g_a[k] == g_ref[k]);
                    bool split = true;
                    for (int i = 0; i < k; ++i) { split = split && !(g_a[k] < g_a[i]); }
                    for (int i = k + 1; i < n; ++i) { split = split && !(g_a[i] < g_a[k]); }
                    CHECK(split);
                }
            }
        }
    }
}

// 이동만 되는 타입(힙 메모리). 새거나 두 번 지우면 ASan 이 잡음.
static void testMoveOnly() {
    static const int NS[] = { 0, 1, 16, 17, 33, 100, 1000 };
    for (int n : NS) {
        Boxed* a = new Boxed[size_t(n ? n : 1)];
        Boxed* b = new Boxed[size_t(n ? n : 1)];
        for (int i = 0; i < n; ++i) {
            const int v = int(rnd() % 50u);
            a[i] = Boxed(v);
            b[i] = Boxed(v);
        }
        yr::sort(a, a + n);
        yr::stableSort(b, b + n);
        bool ok = true;
        for (int i = 0; i < n; ++i) { ok = ok && a[i].p && b[i].p && *a[i].p == *b[i].p && (i == 0 || !(*a[i].p < *a[i - 1].p)); }
        CHECK(ok);
        if (n) {
            yr::nthElement(a, a + n / 2, a + n);
            for (int i = 0; i < n; ++i) { yr::pushHeap(b, b + i + 1); }
            for (int i = n; i > 1; --i) { yr::popHeap(b, b + i); }
            ok = true;
            for (int i = 0; i < n; ++i) { ok = ok && a[i].p && b[i].p; }
            for (int i = 1; i < n; ++i) { ok = ok && !(*b[i].p < *b[i - 1].p); }
            CHECK(ok);
        }
        delete[] a;
        delete[] b;
    }
}

int main() {
    testValue();
    testFindModify();
    testBounds();
    testHeap();
    testSort();
    testMoveOnly();
    std::printf("algorithm: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
