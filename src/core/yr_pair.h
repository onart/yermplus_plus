#ifndef YR_PAIR_H_
#define YR_PAIR_H_

// 짝(spec-24 SD 3+5, std::pair 대신). 칸이 공개된 집합체라 구조화 바인딩(auto [a, b] = p)이 STL 없이 됩니다.
// 복사·이동 성질은 칸을 따릅니다(칸이 unique 면 짝도 이동만). 깊은 복사는 clone()(칸마다 detail::cloneOf, yr_tmp.h). ==·< 는 사전 순.

#include "yr_tmp.h"

namespace yr {

    template<class A, class B>
    struct Pair {
        A first;
        B second;

        Pair clone() const { return Pair{ detail::cloneOf(first), detail::cloneOf(second) }; }
    };

    template<class A, class B>
    Pair(A, B) -> Pair<A, B>;

    template<class A, class B>
    bool operator==(const Pair<A, B>& x, const Pair<A, B>& y) { return x.first == y.first && x.second == y.second; }
    template<class A, class B>
    bool operator!=(const Pair<A, B>& x, const Pair<A, B>& y) { return !(x == y); }
    template<class A, class B>
    bool operator<(const Pair<A, B>& x, const Pair<A, B>& y) { return x.first < y.first || (!(y.first < x.first) && x.second < y.second); }

}

#endif
