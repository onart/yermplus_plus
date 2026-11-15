#ifndef YR_ARRAY_H_
#define YR_ARRAY_H_

// 배열(spec-24 SD 3+5, std::vector 대신). 원소는 한 덩이로 붙어 있고, 반복자는 날 포인터(T*)입니다.
//
//   Array<T>               늘어나는 배열. 포인터 + uint32_t 크기·용량(16 바이트). 기본 생성은 용량 0(할당 없음), 첫 추가 때
//                          max(4, 16 바이트분), 그 뒤 ×2. 원소 40억 개가 한도(넘으면 YR_DEBUG_ALERT 뒤 중단).
//   Array<T, Grow::FIXED>  용량이 늘지 않는 배열. 용량은 reserve(n) 한 번(또는 Array(n))으로 정하고 다시 할당하지 않아 원소 포인터가
//                          끝까지 그대로입니다. 넘치면(용량보다 많이 넣기·더 큰 reserve) YR_DEBUG_ALERT 뒤 넣지 않고 false(insert 는 nullptr).
//   InlineArray<T, N>      객체 안에 T N 개 칸(힙 없음). 넘침은 FIXED 와 같습니다.
//   DeepCopyArray<T>       = Array<T, Grow::DYNAMIC, Own::DEEP_COPY>: 복사 생성·대입이 깊은 복사(복사돼야 하는 기록 구조체의 멤버용).
//
// 소유는 기본이 unique 입니다: 이동만 되고, 복사는 clone() 으로 드러내 합니다(숨은 깊은 복사를 막음). Own::DEEP_COPY 만 암시 복사됩니다.
// 할당은 malloc·realloc·free 이고 할당자 매개변수는 없습니다. 자람·해제는 yr_array.cpp 의 비템플릿 핵심이 바이트로 합니다.
// T 가 trivially copyable 이면 realloc 하나로(제자리 확장이면 복사 없음), 아니면 이 헤더가 만든 옮김 함수(이동 생성 + 소멸)를 넘겨 옮깁니다.
// 자기 원소를 넣는 pushBack(a[0]) 처럼 자랄 때 사라질 값도 안전합니다(먼저 복사해 둠).
//
// std 와 오가기(호환 층): std::vector → Array 는 Array(v.data(), v.size()), Array → std::vector 는 std::vector<T>(a.begin(), a.end()).
// 이 헤더는 <new>·<type_traits>·<utility> 를 넣지 않습니다(TU 마다 다시 읽지 않게) — 자리 지정 생성은 꼬리표가 붙은 자체 new,
// 이동은 static_cast<T&&>, 종류 판정은 컴파일러 내장(__is_trivially_copyable·__is_trivial)입니다.

#include <cstddef>
#include <cstdint>
#include <initializer_list>

namespace yr::detail {
    /// 자리 지정 생성용 꼬리표(표준 <new> 의 operator new(size_t, void*) 를 넣지 않으려고 따로 둠).
    struct ArrayPlace {};
    /// 옮김: dst(초기화 안 된 자리)에 src 의 n 개를 이동 생성하고 src 의 것들을 소멸합니다.
    using ArrayRelocate = void (*)(void* dst, void* src, size_t n);
    /// 용량을 needed 이상으로 늘린 새 덩이를 돌려줍니다(원소 size 개를 옮기고 옛 덩이는 해제). exact 면 needed 그대로(reserve),
    /// 아니면 max(needed, 용량 × 2, 처음 자리). relocate 가 nullptr 이면 realloc 으로 비트 옮김.
    void* arrayGrow(void* data, uint32_t size, uint32_t* capacity, size_t elementSize, size_t needed, bool exact, ArrayRelocate relocate);
    void arrayFree(void* data);
    /// 용량 고정 배열이 넘침(YR_DEBUG_ALERT — 헤더에 yr_log.h 를 넣지 않으려고 cpp 에).
    void arrayOverflow(size_t needed, size_t capacity);
    /// 바이트 복사(겹치지 않음)·옮김(겹쳐도 됨)·0 채우기 — trivial 원소의 묶음 처리(헤더에 <cstring> 을 넣지 않으려고 cpp 에).
    void arrayCopy(void* dst, const void* src, size_t bytes);
    void arrayMove(void* dst, const void* src, size_t bytes);
    void arrayZero(void* dst, size_t bytes);

    /// T 에 clone() 이 있는가(<type_traits> 없이). clone() 이 있으면 Array 의 깊은 복사가 원소마다 그것을 씁니다(unique 원소).
    template<class T> T&& arrayDeclval() noexcept;
    template<class T, class = void> struct ArrayHasClone { static constexpr bool VALUE = false; };
    template<class T> struct ArrayHasClone<T, decltype((void)arrayDeclval<const T&>().clone())> { static constexpr bool VALUE = true; };

    template<bool BOUNDED> struct ArrayResult { using Type = void; };
    template<> struct ArrayResult<true> { using Type = bool; };
    template<bool BOUNDED, class T> struct ArrayEmplaceResult { using Type = T&; };
    template<class T> struct ArrayEmplaceResult<true, T> { using Type = bool; };
}

inline void* operator new(size_t, yr::detail::ArrayPlace, void* p) noexcept { return p; }
inline void operator delete(void*, yr::detail::ArrayPlace, void*) noexcept {}

namespace yr {

    /// Array 의 자람: DYNAMIC 은 늘어남, FIXED 는 reserve 한 번으로 정한 용량에서 멈춤.
    enum class Grow : uint8_t { DYNAMIC, FIXED };
    /// 소유: UNIQUE 는 이동만(복사는 clone()), DEEP_COPY 는 복사 생성·대입이 깊은 복사.
    enum class Own : uint8_t { UNIQUE, DEEP_COPY };

    namespace detail {
        /// 원소 연산(늘어나는 배열·용량 고정 배열·인라인 배열이 같이 씀). Self 는 store()·count()·room()·ensure(needed, exact) 를 둡니다.
        /// BOUNDED 면 넣는 연산이 bool(넘침이면 false, insert 는 nullptr)을, 아니면 void(emplaceBack 은 T&)를 돌려줍니다.
        template<class Self, class T, bool BOUNDED>
        class ArrayOps {
            using R = typename ArrayResult<BOUNDED>::Type;
        public:
            size_t size() const noexcept { return self().count(); }
            size_t capacity() const noexcept { return self().room(); }
            bool empty() const noexcept { return self().count() == 0; }
            T* data() noexcept { return self().store(); }
            const T* data() const noexcept { return self().store(); }
            T* begin() noexcept { return self().store(); }
            T* end() noexcept { return self().store() + self().count(); }
            const T* begin() const noexcept { return self().store(); }
            const T* end() const noexcept { return self().store() + self().count(); }
            T& operator[](size_t i) noexcept { return self().store()[i]; }
            const T& operator[](size_t i) const noexcept { return self().store()[i]; }
            T& front() noexcept { return self().store()[0]; }
            const T& front() const noexcept { return self().store()[0]; }
            T& back() noexcept { return self().store()[self().count() - 1]; }
            const T& back() const noexcept { return self().store()[self().count() - 1]; }

            R pushBack(const T& v) {
                const uint32_t n = self().count();
                if (n == self().room()) {
                    T copy(v);   // v 가 이 배열의 원소일 수 있음(자라면 사라짐)
                    if (!self().ensure(size_t(n) + 1, false)) { return fail(); }
                    new (ArrayPlace{}, self().store() + n) T(static_cast<T&&>(copy));
                }
                else { new (ArrayPlace{}, self().store() + n) T(v); }
                self().setCount(n + 1);
                return done();
            }
            R pushBack(T&& v) {
                const uint32_t n = self().count();
                if (n == self().room()) {
                    T moved(static_cast<T&&>(v));
                    if (!self().ensure(size_t(n) + 1, false)) { return fail(); }
                    new (ArrayPlace{}, self().store() + n) T(static_cast<T&&>(moved));
                }
                else { new (ArrayPlace{}, self().store() + n) T(static_cast<T&&>(v)); }
                self().setCount(n + 1);
                return done();
            }
            /// 끝에 그 자리에서 만듭니다(늘어나는 배열은 만든 원소, 용량 고정은 bool). 인자가 이 배열의 원소를 가리키면 pushBack(T(…)) 으로
            /// 쓰십시오(자라면 사라짐).
            template<class... Args>
            typename ArrayEmplaceResult<BOUNDED, T>::Type emplaceBack(Args&&... args) {
                const uint32_t n = self().count();
                if (n == self().room() && !self().ensure(size_t(n) + 1, false)) {
                    if constexpr (BOUNDED) { return false; }
                }
                T* p = new (ArrayPlace{}, self().store() + n) T(static_cast<Args&&>(args)...);
                self().setCount(n + 1);
                if constexpr (BOUNDED) {
                    (void)p;
                    return true;
                }
                else { return *p; }
            }
            void popBack() noexcept {
                const uint32_t n = self().count() - 1;
                self().setCount(n);
                if constexpr (!__is_trivially_copyable(T)) { self().store()[n].~T(); }
            }

            /// n 개로(늘면 값 초기화).
            R resize(size_t n) {
                if (n > self().room() && !self().ensure(n, false)) { return fail(); }
                T* d = self().store();
                const size_t s = self().count();
                if constexpr (__is_trivial(T)) {
                    if (n > s) { arrayZero(d + s, (n - s) * sizeof(T)); }
                }
                else {
                    for (size_t i = s; i < n; ++i) { new (ArrayPlace{}, d + i) T(); }
                    for (size_t i = n; i < s; ++i) { d[i].~T(); }
                }
                self().setCount(uint32_t(n));
                return done();
            }
            R resize(size_t n, const T& v) {
                T copy(v);
                if (n > self().room() && !self().ensure(n, false)) { return fail(); }
                T* d = self().store();
                const size_t s = self().count();
                for (size_t i = s; i < n; ++i) { new (ArrayPlace{}, d + i) T(copy); }
                if constexpr (!__is_trivially_copyable(T)) {
                    for (size_t i = n; i < s; ++i) { d[i].~T(); }
                }
                self().setCount(uint32_t(n));
                return done();
            }
            /// 용량을 n 이상으로(늘어나는 배열은 정확히 n, 용량 고정 배열은 처음 한 번 정함 — 더 크면 넘침).
            R reserve(size_t n) {
                if (n > self().room() && !self().ensure(n, true)) { return fail(); }
                return done();
            }
            void clear() noexcept {
                destroyAll();
                self().setCount(0);
            }
            /// [p, p + n) 로 바꿉니다. p 는 이 배열 밖이어야 합니다.
            R assign(const T* p, size_t n) {
                clear();
                if (n > self().room() && !self().ensure(n, true)) { return fail(); }
                T* d = self().store();
                if constexpr (__is_trivially_copyable(T)) {
                    if (n) { arrayCopy(d, p, n * sizeof(T)); }
                }
                else {
                    for (size_t i = 0; i < n; ++i) { new (ArrayPlace{}, d + i) T(p[i]); }
                }
                self().setCount(uint32_t(n));
                return done();
            }
            R assign(size_t n, const T& v) {
                T copy(v);
                clear();
                if (n > self().room() && !self().ensure(n, true)) { return fail(); }
                T* d = self().store();
                for (size_t i = 0; i < n; ++i) { new (ArrayPlace{}, d + i) T(copy); }
                self().setCount(uint32_t(n));
                return done();
            }
            /// pos 앞에 넣고 넣은 자리를 돌려줍니다(용량 고정 배열이 넘치면 nullptr).
            T* insert(const T* pos, const T& v) {
                T copy(v);
                return insertMoved(pos, &copy, 1);
            }
            T* insert(const T* pos, T&& v) {
                T moved(static_cast<T&&>(v));
                return insertMoved(pos, &moved, 1);
            }
            /// pos 앞에 [first, last) 를 복사해 넣습니다. 범위는 이 배열 밖이어야 합니다.
            T* insert(const T* pos, const T* first, const T* last) {
                const size_t at = size_t(pos - self().store());
                const size_t n = size_t(last - first);
                if (n == 0) { return self().store() + at; }
                if (size_t(self().count()) + n > self().room() && !self().ensure(size_t(self().count()) + n, false)) { return nullptr; }
                openGap(at, n);
                T* d = self().store();
                for (size_t i = 0; i < n; ++i) { new (ArrayPlace{}, d + at + i) T(first[i]); }
                self().setCount(self().count() + uint32_t(n));
                return d + at;
            }
            /// pos 를 빼고 그 뒤 원소(없으면 end())를 돌려줍니다.
            T* erase(const T* pos) { return erase(pos, pos + 1); }
            T* erase(const T* first, const T* last) {
                T* d = self().store();
                const size_t s = self().count();
                const size_t at = size_t(first - d);
                const size_t n = size_t(last - first);
                if (n == 0) { return d + at; }
                if constexpr (__is_trivially_copyable(T)) {
                    arrayMove(d + at, d + at + n, (s - at - n) * sizeof(T));
                }
                else {
                    for (size_t i = at; i + n < s; ++i) { d[i] = static_cast<T&&>(d[i + n]); }
                    for (size_t i = s - n; i < s; ++i) { d[i].~T(); }
                }
                self().setCount(uint32_t(s - n));
                return d + at;
            }

            bool operator==(const ArrayOps& o) const {
                const size_t s = self().count();
                if (s != static_cast<const Self&>(o).count()) { return false; }
                const T* a = self().store();
                const T* b = static_cast<const Self&>(o).store();
                for (size_t i = 0; i < s; ++i) {
                    if (!(a[i] == b[i])) { return false; }
                }
                return true;
            }
            bool operator!=(const ArrayOps& o) const { return !(*this == o); }

        protected:
            Self& self() noexcept { return static_cast<Self&>(*this); }
            const Self& self() const noexcept { return static_cast<const Self&>(*this); }
            static R fail() {
                if constexpr (BOUNDED) { return false; }
            }
            static R done() {
                if constexpr (BOUNDED) { return true; }
            }
            static void relocate(void* dst, void* src, size_t n) {
                T* d = static_cast<T*>(dst);
                T* s = static_cast<T*>(src);
                for (size_t i = 0; i < n; ++i) {
                    new (ArrayPlace{}, d + i) T(static_cast<T&&>(s[i]));
                    s[i].~T();
                }
            }
            void destroyAll() noexcept {
                if constexpr (!__is_trivially_copyable(T)) {
                    T* d = self().store();
                    const size_t s = self().count();
                    for (size_t i = 0; i < s; ++i) { d[i].~T(); }
                }
            }
            /// 빈 배열(용량은 이미 있음)에 src 의 n 개를 깊은 복사로 채웁니다(원소에 clone() 이 있으면 그것, 없으면 복사 생성).
            void cloneFrom(const T* src, size_t n) {
                if constexpr (ArrayHasClone<T>::VALUE) {
                    if (n > self().room() && !self().ensure(n, true)) { return; }
                    T* d = self().store();
                    for (size_t i = 0; i < n; ++i) { new (ArrayPlace{}, d + i) T(src[i].clone()); }
                    self().setCount(uint32_t(n));
                }
                else { this->assign(src, n); }
            }
            /// 원소들을 dst(초기화 안 된 자리)로 이동 생성하고 여기 것은 소멸합니다(인라인 배열의 이동).
            void moveOutTo(T* dst) noexcept {
                T* d = self().store();
                const size_t s = self().count();
                if constexpr (__is_trivially_copyable(T)) {
                    if (s) { arrayCopy(dst, d, s * sizeof(T)); }
                }
                else {
                    for (size_t i = 0; i < s; ++i) {
                        new (ArrayPlace{}, dst + i) T(static_cast<T&&>(d[i]));
                        d[i].~T();
                    }
                }
            }
            /// [at, 크기) 를 n 칸 뒤로 밀어 [at, at + n) 를 초기화 안 된 자리로 비웁니다(용량은 이미 있음).
            void openGap(size_t at, size_t n) {
                T* d = self().store();
                const size_t s = self().count();
                if constexpr (__is_trivially_copyable(T)) {
                    arrayMove(d + at + n, d + at, (s - at) * sizeof(T));
                }
                else {
                    for (size_t i = s; i-- > at;) {
                        new (ArrayPlace{}, d + i + n) T(static_cast<T&&>(d[i]));
                        d[i].~T();
                    }
                }
            }
            T* insertMoved(const T* pos, T* values, size_t n) {
                const size_t at = size_t(pos - self().store());
                if (size_t(self().count()) + n > self().room() && !self().ensure(size_t(self().count()) + n, false)) { return nullptr; }
                openGap(at, n);
                T* d = self().store();
                for (size_t i = 0; i < n; ++i) { new (ArrayPlace{}, d + at + i) T(static_cast<T&&>(values[i])); }
                self().setCount(self().count() + uint32_t(n));
                return d + at;
            }
        };
    }

    template<class T, Grow G = Grow::DYNAMIC, Own O = Own::UNIQUE>
    class Array;

    /// unique 판(기본). DEEP_COPY 판은 아래 부분 특수화가 이것을 물려받아 복사만 더합니다.
    template<class T, Grow G>
    class Array<T, G, Own::UNIQUE> : public detail::ArrayOps<Array<T, G, Own::UNIQUE>, T, G == Grow::FIXED> {
        using Ops = detail::ArrayOps<Array<T, G, Own::UNIQUE>, T, G == Grow::FIXED>;
        friend Ops;
    public:
        Array() noexcept = default;
        /// 원소 n 개(값 초기화 — 수는 0). 용량 고정 배열은 용량도 n.
        explicit Array(size_t n) {
            this->reserve(n);
            this->resize(n);
        }
        Array(size_t n, const T& v) { this->assign(n, v); }
        /// [p, p + n) 를 복사(std::vector 등에서 옮겨 올 때).
        Array(const T* p, size_t n) { this->assign(p, n); }
        Array(std::initializer_list<T> init) { this->assign(init.begin(), init.size()); }
        /// 다른 타입의 목록에서 원소마다 T(u) 로 만듭니다(예: Array<String>{ "a", "b" } — String 은 복사가 안 되어 위 꼴로는 못 만듦).
        template<class U>
        Array(std::initializer_list<U> init) {
            this->reserve(init.size());
            for (const U& u : init) { this->emplaceBack(u); }
        }
        Array(const Array&) = delete;
        Array& operator=(const Array&) = delete;
        Array(Array&& o) noexcept : data_(o.data_), size_(o.size_), capacity_(o.capacity_) {
            o.data_ = nullptr;
            o.size_ = o.capacity_ = 0;
        }
        Array& operator=(Array&& o) noexcept {
            if (this != &o) {
                this->destroyAll();
                detail::arrayFree(data_);
                data_ = o.data_;
                size_ = o.size_;
                capacity_ = o.capacity_;
                o.data_ = nullptr;
                o.size_ = o.capacity_ = 0;
            }
            return *this;
        }
        Array& operator=(std::initializer_list<T> init) {
            this->assign(init.begin(), init.size());
            return *this;
        }
        ~Array() {
            this->destroyAll();
            detail::arrayFree(data_);
        }

        /// 깊은 복사(같은 용량 꼴 — 용량 고정 배열은 같은 용량). 원소에 clone() 이 있으면 원소마다 그것으로.
        Array clone() const {
            Array r;
            r.reserve(G == Grow::FIXED ? capacity_ : size_);
            r.cloneFrom(data_, size_);
            return r;
        }
        void swap(Array& o) noexcept {
            T* d = data_;
            const uint32_t s = size_, c = capacity_;
            data_ = o.data_;
            size_ = o.size_;
            capacity_ = o.capacity_;
            o.data_ = d;
            o.size_ = s;
            o.capacity_ = c;
        }

    private:
        T* store() const noexcept { return data_; }
        uint32_t count() const noexcept { return size_; }
        uint32_t room() const noexcept { return capacity_; }
        void setCount(uint32_t n) noexcept { size_ = n; }
        /// 용량을 needed 이상으로. 늘어나는 배열은 자람, 용량 고정 배열은 아직 할당이 없을 때 exact 한 번만(그 밖은 넘침).
        bool ensure(size_t needed, bool exact) {
            if constexpr (G == Grow::FIXED) {
                if (!exact || capacity_ != 0) {
                    detail::arrayOverflow(needed, capacity_);
                    return false;
                }
            }
            if constexpr (__is_trivially_copyable(T)) {
                data_ = static_cast<T*>(detail::arrayGrow(data_, size_, &capacity_, sizeof(T), needed, exact, nullptr));
            }
            else {
                data_ = static_cast<T*>(detail::arrayGrow(data_, size_, &capacity_, sizeof(T), needed, exact, &Ops::relocate));
            }
            return true;
        }

        T* data_ = nullptr;
        uint32_t size_ = 0;
        uint32_t capacity_ = 0;
    };

    /// 깊은 복사 판: unique 판에 복사 생성·대입(원소 복사)을 더합니다.
    template<class T, Grow G>
    class Array<T, G, Own::DEEP_COPY> : public Array<T, G, Own::UNIQUE> {
        using Base = Array<T, G, Own::UNIQUE>;
    public:
        using Base::Base;
        Array() noexcept = default;
        Array(const Array& o) : Base() {
            this->reserve(G == Grow::FIXED ? o.capacity() : o.size());
            this->cloneFrom(o.data(), o.size());
        }
        Array(Array&& o) noexcept : Base(static_cast<Base&&>(o)) {}
        /// unique 판에서 옮겨 옴(그 반대는 clone()·이동으로).
        Array(Base&& o) noexcept : Base(static_cast<Base&&>(o)) {}
        Array& operator=(const Array& o) {
            if (this != &o) {
                this->clear();
                this->cloneFrom(o.data(), o.size());
            }
            return *this;
        }
        Array& operator=(Array&& o) noexcept {
            Base::operator=(static_cast<Base&&>(o));
            return *this;
        }
        Array& operator=(std::initializer_list<T> init) {
            this->assign(init.begin(), init.size());
            return *this;
        }
        Array clone() const { return *this; }
    };

    template<class T>
    using DeepCopyArray = Array<T, Grow::DYNAMIC, Own::DEEP_COPY>;

    template<class T, uint32_t N>
    class InlineArray : public detail::ArrayOps<InlineArray<T, N>, T, true> {
        using Ops = detail::ArrayOps<InlineArray<T, N>, T, true>;
        friend Ops;
        static_assert(N > 0, "InlineArray 칸 수는 1 이상");
    public:
        InlineArray() noexcept {}
        explicit InlineArray(size_t n) { this->resize(n); }
        InlineArray(size_t n, const T& v) { this->assign(n, v); }
        InlineArray(const T* p, size_t n) { this->assign(p, n); }
        InlineArray(std::initializer_list<T> init) { this->assign(init.begin(), init.size()); }
        template<class U>
        InlineArray(std::initializer_list<U> init) {
            for (const U& u : init) { this->emplaceBack(u); }
        }
        InlineArray(const InlineArray&) = delete;
        InlineArray& operator=(const InlineArray&) = delete;
        /// 원소를 하나씩 옮깁니다(객체 안 칸이라 포인터를 넘길 수 없음). o 는 빈 배열이 됩니다.
        InlineArray(InlineArray&& o) noexcept {
            o.moveOutTo(store());
            size_ = o.size_;
            o.size_ = 0;
        }
        InlineArray& operator=(InlineArray&& o) noexcept {
            if (this != &o) {
                this->destroyAll();
                o.moveOutTo(store());
                size_ = o.size_;
                o.size_ = 0;
            }
            return *this;
        }
        ~InlineArray() { this->destroyAll(); }

        InlineArray clone() const {
            InlineArray r;
            r.cloneFrom(store(), size_);
            return r;
        }

    private:
        T* store() const noexcept { return reinterpret_cast<T*>(const_cast<unsigned char*>(storage_)); }
        uint32_t count() const noexcept { return size_; }
        static uint32_t room() noexcept { return N; }
        void setCount(uint32_t n) noexcept { size_ = n; }
        bool ensure(size_t needed, bool) {
            detail::arrayOverflow(needed, N);
            return false;
        }

        alignas(T) unsigned char storage_[sizeof(T) * N];
        uint32_t size_ = 0;
    };

}

#endif
