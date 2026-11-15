#ifndef YR_ALGORITHM_H_
#define YR_ALGORITHM_H_

// 알고리즘(spec-24 SD 유형 8, <algorithm> 대신). 헤더는 <cstddef>·<initializer_list>·<new>·<type_traits> 만.
//
//   값        min·max(둘, 또는 {…})·clamp       — std 와 같은 뜻(같으면 앞의 것, 참조를 돌려줌)
//   정렬      sort(introsort, 안정 아님)·stableSort(병합, 임시 버퍼 하나)·nthElement
//   찾기      find·findIf·lowerBound·upperBound
//   고치기    removeIf(남길 것을 앞으로, 새 끝)·unique(이웃 같은 것 하나만, 새 끝)·fill
//   견주기    equal
//   힙        pushHeap·popHeap(최대 힙 — comp 가 "a 가 b 보다 앞" 이 아니라 std 처럼 "a < b")
//
// 반복자는 임의 접근(포인터·Array 의 T*)만. 비교자 기본은 <. 예외 없음(코딩 규칙).
// 한두 자리만 쓰는 것(copy·transform·merge 등)은 그 자리에서 고리로 씁니다.

#include <cstddef>
#include <initializer_list>
#include <new>
#include <type_traits>

namespace yr {

    namespace detail {
        struct AlgoLess {
            template<class A, class B>
            constexpr bool operator()(const A& a, const B& b) const { return a < b; }
        };
        template<class It>
        using AlgoValue = std::remove_cv_t<std::remove_reference_t<decltype(*std::declval<It>())>>;
    }

    // ------------------------------------------------------------------ 값

    template<class T>
    constexpr const T& min(const T& a, const T& b) { return b < a ? b : a; }
    template<class T>
    constexpr const T& max(const T& a, const T& b) { return a < b ? b : a; }
    template<class T>
    constexpr T min(std::initializer_list<T> l) {
        const T* r = l.begin();
        for (const T* p = l.begin() + 1; p < l.end(); ++p) { if (*p < *r) { r = p; } }
        return *r;
    }
    template<class T>
    constexpr T max(std::initializer_list<T> l) {
        const T* r = l.begin();
        for (const T* p = l.begin() + 1; p < l.end(); ++p) { if (*r < *p) { r = p; } }
        return *r;
    }
    /// lo ≤ hi 여야 합니다.
    template<class T>
    constexpr const T& clamp(const T& v, const T& lo, const T& hi) { return v < lo ? lo : hi < v ? hi : v; }

    // ------------------------------------------------------------------ 찾기·고치기

    template<class It, class T>
    It find(It first, It last, const T& v) {
        for (; first != last; ++first) { if (*first == v) { break; } }
        return first;
    }
    template<class It, class P>
    It findIf(It first, It last, P pred) {
        for (; first != last; ++first) { if (pred(*first)) { break; } }
        return first;
    }
    /// v 보다 작지 않은 첫 자리(comp(e, v) 가 거짓인 첫 것).
    template<class It, class T, class C = detail::AlgoLess>
    It lowerBound(It first, It last, const T& v, C comp = {}) {
        ptrdiff_t n = last - first;
        while (n > 0) {
            const ptrdiff_t h = n / 2;
            if (comp(first[h], v)) {
                first += h + 1;
                n -= h + 1;
            }
            else { n = h; }
        }
        return first;
    }
    /// v 보다 큰 첫 자리(comp(v, e) 가 참인 첫 것).
    template<class It, class T, class C = detail::AlgoLess>
    It upperBound(It first, It last, const T& v, C comp = {}) {
        ptrdiff_t n = last - first;
        while (n > 0) {
            const ptrdiff_t h = n / 2;
            if (!comp(v, first[h])) {
                first += h + 1;
                n -= h + 1;
            }
            else { n = h; }
        }
        return first;
    }
    /// pred 가 거짓인 것만 차례대로 앞으로 옮기고 새 끝을 돌려줍니다(뒤는 옮겨진 껍데기 — erase 로 자름).
    template<class It, class P>
    It removeIf(It first, It last, P pred) {
        first = findIf(first, last, pred);
        if (first == last) { return first; }
        for (It i = first + 1; i != last; ++i) {
            if (!pred(*i)) {
                *first = static_cast<detail::AlgoValue<It>&&>(*i);
                ++first;
            }
        }
        return first;
    }
    /// 이웃한 같은 것(==)을 하나만 남기고 새 끝을 돌려줍니다.
    template<class It>
    It unique(It first, It last) {
        if (first == last) { return last; }
        It w = first;
        for (It i = first + 1; i != last; ++i) {
            if (!(*w == *i)) {
                ++w;
                if (w != i) { *w = static_cast<detail::AlgoValue<It>&&>(*i); }
            }
        }
        return w + 1;
    }
    template<class It, class T>
    void fill(It first, It last, const T& v) {
        for (; first != last; ++first) { *first = v; }
    }
    /// [first, last) 와 other 에서 같은 길이가 모두 같은가(==).
    template<class It, class Jt>
    bool equal(It first, It last, Jt other) {
        for (; first != last; ++first, ++other) { if (!(*first == *other)) { return false; } }
        return true;
    }

    // ------------------------------------------------------------------ 힙(최대 힙)

    /// [first, last − 1) 이 힙일 때 last − 1 을 끼워 넣습니다.
    template<class It, class C = detail::AlgoLess>
    void pushHeap(It first, It last, C comp = {}) {
        using T = detail::AlgoValue<It>;
        ptrdiff_t i = (last - first) - 1;
        if (i <= 0) { return; }
        T v = static_cast<T&&>(first[i]);
        while (i > 0) {
            const ptrdiff_t parent = (i - 1) / 2;
            if (!comp(first[parent], v)) { break; }
            first[i] = static_cast<T&&>(first[parent]);
            i = parent;
        }
        first[i] = static_cast<T&&>(v);
    }
    /// 맨 위(가장 큰 것)를 last − 1 로 보내고 [first, last − 1) 을 다시 힙으로.
    template<class It, class C = detail::AlgoLess>
    void popHeap(It first, It last, C comp = {}) {
        using T = detail::AlgoValue<It>;
        const ptrdiff_t n = (last - first) - 1;
        if (n <= 0) { return; }
        T v = static_cast<T&&>(first[n]);
        first[n] = static_cast<T&&>(first[0]);
        ptrdiff_t i = 0;
        for (;;) {
            ptrdiff_t c = 2 * i + 1;
            if (c >= n) { break; }
            if (c + 1 < n && comp(first[c], first[c + 1])) { ++c; }
            if (!comp(v, first[c])) { break; }
            first[i] = static_cast<T&&>(first[c]);
            i = c;
        }
        first[i] = static_cast<T&&>(v);
    }

    // ------------------------------------------------------------------ 정렬

    namespace detail {
        template<class It, class C>
        void insertionSort(It first, It last, C& comp) {
            using T = AlgoValue<It>;
            if (first == last) { return; }
            for (It i = first + 1; i != last; ++i) {
                T v = static_cast<T&&>(*i);
                It j = i;
                for (; j != first && comp(v, *(j - 1)); --j) { *j = static_cast<T&&>(*(j - 1)); }
                *j = static_cast<T&&>(v);
            }
        }
        template<class It, class C>
        void heapSort(It first, It last, C& comp) {
            for (It i = first + 1; i <= last; ++i) { pushHeap(first, i, comp); }
            for (It i = last; i - first > 1; --i) { popHeap(first, i, comp); }
        }
        /// (first + 1, 가운데, last − 1) 셋을 차례로 놓고 가운데 것을 축으로 first 에 옮긴 뒤 나눔(축을 복사하지 않음 — 이동만 되는 T 도).
        /// 나눈 자리(왼쪽 [first, cut) 은 ≤ 축, 오른쪽 [cut, last) 는 ≥ 축, 둘 다 비지 않음). 길이 3 이상.
        template<class It, class C>
        It hoarePartition(It first, It last, C& comp) {
            using T = AlgoValue<It>;
            It a = first + 1, b = first + (last - first) / 2, c = last - 1;
            if (comp(*b, *a)) { T t = static_cast<T&&>(*b); *b = static_cast<T&&>(*a); *a = static_cast<T&&>(t); }
            if (comp(*c, *b)) {
                T t = static_cast<T&&>(*c); *c = static_cast<T&&>(*b); *b = static_cast<T&&>(t);
                if (comp(*b, *a)) { T u = static_cast<T&&>(*b); *b = static_cast<T&&>(*a); *a = static_cast<T&&>(u); }
            }
            { T t = static_cast<T&&>(*b); *b = static_cast<T&&>(*first); *first = static_cast<T&&>(t); }
            // 이제 *a ≤ 축 ≤ *c 가 양끝 울타리라 두 훑기가 범위를 넘지 않음
            It i = first + 1, j = last;
            for (;;) {
                while (comp(*i, *first)) { ++i; }
                --j;
                while (comp(*first, *j)) { --j; }
                if (!(i < j)) { return i; }
                T t = static_cast<T&&>(*i); *i = static_cast<T&&>(*j); *j = static_cast<T&&>(t);
                ++i;
            }
        }
        template<class It, class C>
        void introSort(It first, It last, C& comp, int depth) {
            while (last - first > 16) {
                if (depth == 0) {
                    detail::heapSort(first, last, comp);
                    return;
                }
                --depth;
                It cut = detail::hoarePartition(first, last, comp);
                // 작은 쪽을 되부르고 큰 쪽은 고리로(되부름 깊이 O(log n))
                if (cut - first < last - cut) {
                    detail::introSort(first, cut, comp, depth);
                    first = cut;
                }
                else {
                    detail::introSort(cut, last, comp, depth);
                    last = cut;
                }
            }
            detail::insertionSort(first, last, comp);
        }
    }

    /// 정렬(안정 아님). 평균 O(n log n), 최악도 O(n log n)(깊이가 넘으면 힙 정렬).
    template<class It, class C = detail::AlgoLess>
    void sort(It first, It last, C comp = {}) {
        int depth = 0;
        for (ptrdiff_t n = last - first; n > 1; n >>= 1) { depth += 2; }
        detail::introSort(first, last, comp, depth);
    }

    /// 안정 정렬(같은 것의 차례 유지). 병합 정렬, 임시 버퍼 n 개(operator new).
    template<class It, class C = detail::AlgoLess>
    void stableSort(It first, It last, C comp = {}) {
        using T = detail::AlgoValue<It>;
        const ptrdiff_t n = last - first;
        if (n <= 16) {
            detail::insertionSort(first, last, comp);
            return;
        }
        T* buf = static_cast<T*>(::operator new(sizeof(T) * size_t(n)));
        // 32 개 덩이를 삽입 정렬한 뒤 넓이를 두 배씩 병합(first ↔ buf 를 오감)
        constexpr ptrdiff_t RUN = 32;
        for (ptrdiff_t s = 0; s < n; s += RUN) { detail::insertionSort(first + s, first + (s + RUN < n ? s + RUN : n), comp); }
        for (ptrdiff_t i = 0; i < n; ++i) { new (buf + i) T(static_cast<T&&>(first[i])); }
        bool inBuf = true;   // 지금 정렬된 덩이들이 buf 에 있음
        for (ptrdiff_t w = RUN; w < n; w *= 2) {
            for (ptrdiff_t lo = 0; lo < n; lo += 2 * w) {
                const ptrdiff_t mid = lo + w < n ? lo + w : n, hi = lo + 2 * w < n ? lo + 2 * w : n;
                ptrdiff_t a = lo, b = mid, o = lo;
                if (inBuf) {
                    while (a < mid && b < hi) { first[o++] = static_cast<T&&>(comp(buf[b], buf[a]) ? buf[b++] : buf[a++]); }
                    while (a < mid) { first[o++] = static_cast<T&&>(buf[a++]); }
                    while (b < hi) { first[o++] = static_cast<T&&>(buf[b++]); }
                }
                else {
                    while (a < mid && b < hi) { buf[o++] = static_cast<T&&>(comp(first[b], first[a]) ? first[b++] : first[a++]); }
                    while (a < mid) { buf[o++] = static_cast<T&&>(first[a++]); }
                    while (b < hi) { buf[o++] = static_cast<T&&>(first[b++]); }
                }
            }
            inBuf = !inBuf;
        }
        if (inBuf) {
            for (ptrdiff_t i = 0; i < n; ++i) { first[i] = static_cast<T&&>(buf[i]); }
        }
        for (ptrdiff_t i = 0; i < n; ++i) { buf[i].~T(); }
        ::operator delete(buf);
    }

    /// nth 자리에 정렬했을 때 올 것을 놓고, 앞은 그보다 크지 않은 것·뒤는 작지 않은 것으로(각 쪽 차례는 정해지지 않음).
    template<class It, class C = detail::AlgoLess>
    void nthElement(It first, It nth, It last, C comp = {}) {
        while (last - first > 16) {
            It cut = detail::hoarePartition(first, last, comp);
            if (nth < cut) { last = cut; }
            else { first = cut; }
        }
        detail::insertionSort(first, last, comp);
    }

}

#endif // YR_ALGORITHM_H_
