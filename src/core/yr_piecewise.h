#ifndef YR_PIECEWISE_H_
#define YR_PIECEWISE_H_

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <new>
#include <utility>

namespace yr {

    /// 고정 크기 조각으로 성장하는 임의접근 배열. std::vector 를 대신합니다.
    ///
    /// 성장해도 **원소가 이동하지 않고 주소가 안정적**입니다. 늘어날 때 재할당되는 것은
    /// 루트 표(포인터 배열)뿐이고 원소가 든 조각은 제자리에 있습니다.
    ///
    /// radix 는 **루트 바로 아래부터 잎 방향**으로 각 단계의 칸 수입니다. 2의 거듭제곱일
    /// 필요는 없습니다. 마지막 값이 곧 **성장 단위**(조각 하나의 칸 수)이고 상한은 없습니다.
    ///
    ///     Piecewise<Slot, 256>          // 루트 표 -> 256칸 조각
    ///     Piecewise<Slot, 100>          // 2의 거듭제곱이 아니어도 됨
    ///     Piecewise<Slot, 64, 256>      // 루트 표 -> 포인터 64개 -> 256칸 조각
    ///
    /// 단계를 늘리면 루트 표가 작아지는 대신 간접이 한 번 더 붙습니다. 원소가 아주 많아
    /// 루트 표 자체가 부담일 때만 의미가 있습니다. 하강은 컴파일 타임에 펼쳐지므로
    /// 나눗셈/나머지는 상수 제수로 접힙니다(2의 거듭제곱이면 시프트/마스크가 됩니다).
    ///
    /// 빈 컨테이너는 아무것도 할당하지 않습니다.
    template<class T, size_t... radix>
    class Piecewise {
        static_assert(sizeof...(radix) >= 1, "단계가 최소 하나는 있어야 합니다");
        static_assert(((radix >= 1) && ...), "각 단계의 칸 수는 1 이상이어야 합니다");

    public:
        /// 루트 아래 고정 단계 수.
        static constexpr size_t LEVELS = sizeof...(radix);

    private:
        // count[d]  = d단계의 칸 수 (d = 0 이 루트 바로 아래)
        // stride[d] = d단계의 한 칸이 담당하는 인덱스 수
        struct Radix {
            size_t count[LEVELS];
            size_t stride[LEVELS];
            size_t span;        // 루트 표 한 칸이 담당하는 인덱스 수. 0 이면 곱셈 넘침
        };
        static constexpr Radix makeRadix() {
            Radix r{ { radix... }, {}, 1 };
            size_t acc = 1;
            for (size_t d = LEVELS; d-- > 0;) {
                r.stride[d] = acc;
                if (acc > size_t(-1) / r.count[d]) { r.span = 0; return r; }   // 넘침
                acc *= r.count[d];
            }
            r.span = acc;
            return r;
        }
        static constexpr Radix RX = makeRadix();
        static_assert(RX.span != 0, "단계 칸 수의 곱이 size_t 를 넘습니다");

    public:
        /// 성장 단위. 조각 하나에 들어가는 칸 수.
        static constexpr size_t PIECE = RX.count[LEVELS - 1];
        /// 루트 표 한 칸이 담당하는 인덱스 수.
        static constexpr size_t SPAN = RX.span;

        // ---- 반복자 -------------------------------------------------------------
        // 임의접근입니다. 현재 조각을 캐시하므로 순차 순회는 조각당 한 번만 트리를 탑니다.
        template<class V, class Cont>
        class Iter {
            template<class, class> friend class Iter;
            friend class Piecewise;
        public:
            using iterator_category = std::random_access_iterator_tag;
            using value_type        = T;
            using difference_type   = std::ptrdiff_t;
            using pointer           = V*;
            using reference         = V&;

            Iter() = default;
            /// iterator -> const_iterator (반대 방향은 컴파일되지 않습니다)
            template<class V2, class C2>
            Iter(const Iter<V2, C2>& o) : c(o.c), idx(o.idx) {}

            reference operator*()  const { return *ptr(); }
            pointer   operator->() const { return  ptr(); }
            reference operator[](difference_type n) const { return *(*this + n); }

            Iter& operator++()    { ++idx; return *this; }
            Iter& operator--()    { --idx; return *this; }
            Iter  operator++(int) { Iter t = *this; ++idx; return t; }
            Iter  operator--(int) { Iter t = *this; --idx; return t; }

            Iter& operator+=(difference_type n) { idx = size_t(difference_type(idx) + n); base = nullptr; return *this; }
            Iter& operator-=(difference_type n) { return operator+=(-n); }
            Iter  operator+(difference_type n) const { Iter t = *this; t += n; return t; }
            Iter  operator-(difference_type n) const { Iter t = *this; t -= n; return t; }
            friend Iter operator+(difference_type n, const Iter& i) { return i + n; }

            // 비교는 iterator / const_iterator 를 섞어도 됩니다.
            // 다른 컨테이너의 반복자는 같지 않다고 답하고, 순서 비교는 성립하지 않습니다.
            template<class V2, class C2>
            difference_type operator-(const Iter<V2, C2>& o) const { return difference_type(idx) - difference_type(o.idx); }

            template<class V2, class C2> bool operator==(const Iter<V2, C2>& o) const { return same(o) && idx == o.idx; }
            template<class V2, class C2> bool operator!=(const Iter<V2, C2>& o) const { return !operator==(o); }
            template<class V2, class C2> bool operator< (const Iter<V2, C2>& o) const { return same(o) && idx <  o.idx; }
            template<class V2, class C2> bool operator> (const Iter<V2, C2>& o) const { return same(o) && idx >  o.idx; }
            template<class V2, class C2> bool operator<=(const Iter<V2, C2>& o) const { return same(o) && idx <= o.idx; }
            template<class V2, class C2> bool operator>=(const Iter<V2, C2>& o) const { return same(o) && idx >= o.idx; }

        private:
            Iter(Cont* c, size_t i) : c(c), idx(i) {}

            template<class V2, class C2>
            bool same(const Iter<V2, C2>& o) const {
                return static_cast<const void*>(c) == static_cast<const void*>(o.c);
            }

            pointer ptr() const {
                if (!base || idx - begin >= PIECE) {
                    begin = idx - (idx % PIECE);
                    base  = c->locate(begin);
                }
                return base + (idx - begin);
            }

            Cont*  c   = nullptr;
            size_t idx = 0;
            mutable pointer base  = nullptr;   // 캐시된 조각. nullptr 이면 무효
            mutable size_t  begin = 0;         // 그 조각의 첫 인덱스
        };

        using iterator       = Iter<T, Piecewise>;
        using const_iterator = Iter<const T, const Piecewise>;

        iterator       begin()        { return iterator(this, 0); }
        iterator       end()          { return iterator(this, count); }
        const_iterator begin()  const { return const_iterator(this, 0); }
        const_iterator end()    const { return const_iterator(this, count); }
        const_iterator cbegin() const { return begin(); }
        const_iterator cend()   const { return end(); }
        // -------------------------------------------------------------------------

        Piecewise() = default;
        Piecewise(const Piecewise&) = delete;
        Piecewise& operator=(const Piecewise&) = delete;

        Piecewise(Piecewise&& o) noexcept
            : table(o.table), tableCap(o.tableCap), count(o.count) {
            o.table = nullptr; o.tableCap = 0; o.count = 0;
        }
        Piecewise& operator=(Piecewise&& o) noexcept {
            if (this != &o) {
                clear(); shrink();
                table = o.table; tableCap = o.tableCap; count = o.count;
                o.table = nullptr; o.tableCap = 0; o.count = 0;
            }
            return *this;
        }
        ~Piecewise() { clear(); shrink(); }

        size_t size() const noexcept { return count; }
        bool empty() const noexcept { return count == 0; }

        T& operator[](size_t i) { return *locate(i); }
        const T& operator[](size_t i) const { return *locate(i); }
        T& back() { return *locate(count - 1); }
        const T& back() const { return *locate(count - 1); }

        template<class... A>
        T& emplace_back(A&&... a) {
            T* p = ::new (static_cast<void*>(ensure(count))) T(std::forward<A>(a)...);
            ++count;
            return *p;
        }

        void pop_back() {
            --count;
            locate(count)->~T();
        }

        void clear() {
            while (count) { pop_back(); }
        }

        /// size() 바깥에 있는 조각과, 그로 인해 빈 상태가 된 상위 노드를 해제하고
        /// 루트 표도 필요한 만큼으로 줄입니다. 원소는 건드리지 않으므로 clear() 뒤에
        /// 부르면 전부 내려갑니다.
        void shrink() {
            for (size_t r = 0; r < tableCap; ++r) { prune<0>(table[r], r * SPAN, count); }

            const size_t need = (count + SPAN - 1) / SPAN;
            if (need == 0) {
                delete[] table; table = nullptr; tableCap = 0;
            }
            else if (need < tableCap) {
                void** t = new void* [need]();
                for (size_t r = 0; r < need; ++r) { t[r] = table[r]; }
                delete[] table; table = t; tableCap = need;
            }
        }

        /// i 가 속한 조각 안에서 i 부터 조각 끝까지 남은 칸 수.
        /// 반복자보다 빠른 조각 단위 순회에 씁니다 - 조각마다 트리를 한 번만 타고
        /// 그 안은 연속 메모리를 직접 훑습니다.
        ///
        ///     for (size_t i = 0; i < v.size(); ) {
        ///         size_t n = v.runAt(i); if (n > v.size() - i) n = v.size() - i;
        ///         T* p = &v[i];
        ///         for (size_t k = 0; k < n; ++k) { /* p[k] */ }
        ///         i += n;
        ///     }
        static constexpr size_t runAt(size_t i) noexcept { return PIECE - (i % PIECE); }

    private:
        static T* newLeaf() {
            return static_cast<T*>(::operator new(sizeof(T) * PIECE, std::align_val_t{ alignof(T) }));
        }
        static void deleteLeaf(void* p) {
            ::operator delete(p, std::align_val_t{ alignof(T) });
        }

        /// 단계 하강. D 가 템플릿 인자라 제수가 컴파일 타임 상수로 접힙니다.
        template<size_t D>
        static T* descend(void* node, size_t i) {
            constexpr size_t at = D;   // RX 접근을 상수 문맥에 묶습니다
            const size_t k = (i / RX.stride[at]) % RX.count[at];
            if constexpr (D + 1 == LEVELS) { return static_cast<T*>(node) + k; }
            else { return descend<D + 1>(static_cast<void**>(node)[k], i); }
        }

        template<size_t D>
        T* climb(void** link, size_t i) {
            constexpr size_t at = D;
            if constexpr (D + 1 == LEVELS) {
                if (!*link) { *link = newLeaf(); }
                return static_cast<T*>(*link) + (i / RX.stride[at]) % RX.count[at];
            }
            else {
                if (!*link) { *link = new void* [RX.count[at]](); }
                return climb<D + 1>(static_cast<void**>(*link) + (i / RX.stride[at]) % RX.count[at], i);
            }
        }

        /// 조각이 이미 있다고 보고 내려갑니다.
        T* locate(size_t i) const { return descend<0>(table[i / SPAN], i); }

        /// 없는 노드를 만들어 가며 내려갑니다. 루트 표가 모자라면 늘립니다.
        T* ensure(size_t i) {
            const size_t r = i / SPAN;
            if (r >= tableCap) { growTable(r + 1); }
            return climb<0>(&table[r], i);
        }

        /// 배증. 옮기는 것은 포인터뿐이라 원소 주소는 영향을 받지 않습니다.
        void growTable(size_t need) {
            size_t cap = tableCap ? tableCap : 4;
            while (cap < need) { cap *= 2; }
            void** t = new void* [cap]();
            for (size_t r = 0; r < tableCap; ++r) { t[r] = table[r]; }
            delete[] table;
            table = t;
            tableCap = cap;
        }

        /// base 는 이 노드가 담당하는 첫 인덱스. keep 이상만 담당하는 조각을 해제합니다.
        /// 반환값은 "이 노드가 해제되어 null 이 되었는가".
        template<size_t D>
        static bool prune(void*& node, size_t base, size_t keep) {
            if (!node) { return true; }
            constexpr size_t at = D;
            if constexpr (D + 1 == LEVELS) {
                if (base >= keep) { deleteLeaf(node); node = nullptr; return true; }
                return false;
            }
            else {
                void** tbl = static_cast<void**>(node);
                bool allEmpty = true;
                for (size_t k = 0; k < RX.count[at]; ++k) {
                    if (!prune<D + 1>(tbl[k], base + k * RX.stride[at], keep)) { allEmpty = false; }
                }
                if (allEmpty) { delete[] tbl; node = nullptr; return true; }
                return false;
            }
        }

        void** table = nullptr;   // LEVELS == 1 이면 각 칸이 잎, 아니면 void* 표
        size_t tableCap = 0;
        size_t count = 0;
    };
}

#endif // YR_PIECEWISE_H_
