#ifndef YR_ARRAY_H_
#define YR_ARRAY_H_

// 가변 배열(spec-24 SD 3+5, std::vector 대신). 원소는 한 덩이로 붙어 있고, 반복자는 날 포인터(T*)입니다.
//
// 꼴: 포인터 + uint32_t 크기·용량(16 바이트). 기본 생성은 용량 0(할당 없음), 첫 추가 때 max(4, 16 바이트분), 그 뒤 ×2.
// 원소 40억 개가 한도입니다(넘으면 자랄 때 YR_DEBUG_ALERT 뒤 중단). 할당은 malloc·realloc·free 이고 할당자 매개변수는 없습니다.
// 자람·해제는 yr_array.cpp 의 비템플릿 핵심이 바이트로 합니다. T 가 trivially copyable 이면 realloc 하나로(제자리 확장이면 복사 없음),
// 아니면 이 헤더가 만든 옮김 함수(이동 생성 + 소멸)를 넘겨 옮깁니다. 빠른 길(자리가 있을 때 추가·첨자·크기)만 인라인입니다.
// 자기 원소를 넣는 pushBack(a[0]) 처럼 자랄 때 사라질 값도 안전합니다(먼저 복사해 둠).
//
// std 와 오가기(호환 층): std::vector → Array 는 Array(v.data(), v.size()), Array → std::vector 는 std::vector<T>(a.begin(), a.end()).
// 이 헤더는 <new>·<type_traits>·<utility> 를 넣지 않습니다(TU 마다 다시 읽지 않게) — 자리 지정 생성은 꼬리표가 붙은 자체 new,
// 이동은 static_cast<T&&>, 종류 판정은 컴파일러 내장(__is_trivially_copyable)입니다.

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
    /// 바이트 복사(겹치지 않음)·옮김(겹쳐도 됨)·0 채우기 — trivial 원소의 묶음 처리(헤더에 <cstring> 을 넣지 않으려고 cpp 에).
    void arrayCopy(void* dst, const void* src, size_t bytes);
    void arrayMove(void* dst, const void* src, size_t bytes);
    void arrayZero(void* dst, size_t bytes);
}

inline void* operator new(size_t, yr::detail::ArrayPlace, void* p) noexcept { return p; }
inline void operator delete(void*, yr::detail::ArrayPlace, void*) noexcept {}

namespace yr {

    template<class T>
    class Array {
    public:
        Array() noexcept = default;
        /// 원소 n 개(값 초기화 — 수는 0).
        explicit Array(size_t n) { resize(n); }
        Array(size_t n, const T& v) { assign(n, v); }
        /// [p, p + n) 를 복사(std::vector 등에서 옮겨 올 때).
        Array(const T* p, size_t n) { assign(p, n); }
        Array(std::initializer_list<T> init) { assign(init.begin(), init.size()); }
        Array(const Array& o) { assign(o.data_, o.size_); }
        Array(Array&& o) noexcept : data_(o.data_), size_(o.size_), capacity_(o.capacity_) {
            o.data_ = nullptr;
            o.size_ = o.capacity_ = 0;
        }
        Array& operator=(const Array& o) {
            if (this != &o) { assign(o.data_, o.size_); }
            return *this;
        }
        Array& operator=(Array&& o) noexcept {
            if (this != &o) {
                destroyAll();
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
            assign(init.begin(), init.size());
            return *this;
        }
        ~Array() {
            destroyAll();
            detail::arrayFree(data_);
        }

        size_t size() const noexcept { return size_; }
        size_t capacity() const noexcept { return capacity_; }
        bool empty() const noexcept { return size_ == 0; }
        T* data() noexcept { return data_; }
        const T* data() const noexcept { return data_; }
        T* begin() noexcept { return data_; }
        T* end() noexcept { return data_ + size_; }
        const T* begin() const noexcept { return data_; }
        const T* end() const noexcept { return data_ + size_; }
        T& operator[](size_t i) noexcept { return data_[i]; }
        const T& operator[](size_t i) const noexcept { return data_[i]; }
        T& front() noexcept { return data_[0]; }
        const T& front() const noexcept { return data_[0]; }
        T& back() noexcept { return data_[size_ - 1]; }
        const T& back() const noexcept { return data_[size_ - 1]; }

        void pushBack(const T& v) {
            if (size_ == capacity_) {
                T copy(v);   // v 가 이 배열의 원소일 수 있음(자라면 사라짐)
                grow(size_t(size_) + 1, false);
                new (detail::ArrayPlace{}, data_ + size_) T(static_cast<T&&>(copy));
            }
            else { new (detail::ArrayPlace{}, data_ + size_) T(v); }
            ++size_;
        }
        void pushBack(T&& v) {
            if (size_ == capacity_) {
                T moved(static_cast<T&&>(v));
                grow(size_t(size_) + 1, false);
                new (detail::ArrayPlace{}, data_ + size_) T(static_cast<T&&>(moved));
            }
            else { new (detail::ArrayPlace{}, data_ + size_) T(static_cast<T&&>(v)); }
            ++size_;
        }
        /// 끝에 그 자리에서 만듭니다. 인자가 이 배열의 원소를 가리키면 pushBack(T(…)) 으로 쓰십시오(자라면 사라짐).
        template<class... Args>
        T& emplaceBack(Args&&... args) {
            if (size_ == capacity_) { grow(size_t(size_) + 1, false); }
            T* p = new (detail::ArrayPlace{}, data_ + size_) T(static_cast<Args&&>(args)...);
            ++size_;
            return *p;
        }
        void popBack() noexcept {
            --size_;
            if constexpr (!__is_trivially_copyable(T)) { data_[size_].~T(); }
        }

        /// n 개로(늘면 값 초기화).
        void resize(size_t n) {
            if (n > capacity_) { grow(n, false); }
            if constexpr (__is_trivial(T)) {
                if (n > size_) { detail::arrayZero(data_ + size_, (n - size_) * sizeof(T)); }
            }
            else {
                for (size_t i = size_; i < n; ++i) { new (detail::ArrayPlace{}, data_ + i) T(); }
                for (size_t i = n; i < size_; ++i) { data_[i].~T(); }
            }
            size_ = uint32_t(n);
        }
        void resize(size_t n, const T& v) {
            if (n > capacity_) {
                T copy(v);
                grow(n, false);
                for (size_t i = size_; i < n; ++i) { new (detail::ArrayPlace{}, data_ + i) T(copy); }
            }
            else {
                for (size_t i = size_; i < n; ++i) { new (detail::ArrayPlace{}, data_ + i) T(v); }
            }
            if constexpr (!__is_trivially_copyable(T)) {
                for (size_t i = n; i < size_; ++i) { data_[i].~T(); }
            }
            size_ = uint32_t(n);
        }
        /// 용량을 n 이상으로(정확히 n — 더 자라는 몫 없음).
        void reserve(size_t n) {
            if (n > capacity_) { grow(n, true); }
        }
        void clear() noexcept {
            destroyAll();
            size_ = 0;
        }
        /// [p, p + n) 로 바꿉니다. p 는 이 배열 밖이어야 합니다.
        void assign(const T* p, size_t n) {
            clear();
            if (n > capacity_) { grow(n, true); }
            if constexpr (__is_trivially_copyable(T)) {
                if (n) { detail::arrayCopy(data_, p, n * sizeof(T)); }
            }
            else {
                for (size_t i = 0; i < n; ++i) { new (detail::ArrayPlace{}, data_ + i) T(p[i]); }
            }
            size_ = uint32_t(n);
        }
        void assign(size_t n, const T& v) {
            T copy(v);
            clear();
            if (n > capacity_) { grow(n, true); }
            for (size_t i = 0; i < n; ++i) { new (detail::ArrayPlace{}, data_ + i) T(copy); }
            size_ = uint32_t(n);
        }
        /// pos 앞에 넣고 넣은 자리를 돌려줍니다.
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
            const size_t at = size_t(pos - data_);
            const size_t n = size_t(last - first);
            if (n == 0) { return data_ + at; }
            if (size_t(size_) + n > capacity_) { grow(size_t(size_) + n, false); }
            openGap(at, n);
            for (size_t i = 0; i < n; ++i) { new (detail::ArrayPlace{}, data_ + at + i) T(first[i]); }
            size_ += uint32_t(n);
            return data_ + at;
        }
        /// pos 를 빼고 그 뒤 원소(없으면 end())를 돌려줍니다.
        T* erase(const T* pos) { return erase(pos, pos + 1); }
        T* erase(const T* first, const T* last) {
            const size_t at = size_t(first - data_);
            const size_t n = size_t(last - first);
            if (n == 0) { return data_ + at; }
            if constexpr (__is_trivially_copyable(T)) {
                detail::arrayMove(data_ + at, data_ + at + n, (size_ - at - n) * sizeof(T));
            }
            else {
                for (size_t i = at; i + n < size_; ++i) { data_[i] = static_cast<T&&>(data_[i + n]); }
                for (size_t i = size_ - n; i < size_; ++i) { data_[i].~T(); }
            }
            size_ -= uint32_t(n);
            return data_ + at;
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

        bool operator==(const Array& o) const {
            if (size_ != o.size_) { return false; }
            for (size_t i = 0; i < size_; ++i) {
                if (!(data_[i] == o.data_[i])) { return false; }
            }
            return true;
        }
        bool operator!=(const Array& o) const { return !(*this == o); }

    private:
        static void relocate(void* dst, void* src, size_t n) {
            T* d = static_cast<T*>(dst);
            T* s = static_cast<T*>(src);
            for (size_t i = 0; i < n; ++i) {
                new (detail::ArrayPlace{}, d + i) T(static_cast<T&&>(s[i]));
                s[i].~T();
            }
        }
        void grow(size_t needed, bool exact) {
            if constexpr (__is_trivially_copyable(T)) {
                data_ = static_cast<T*>(detail::arrayGrow(data_, size_, &capacity_, sizeof(T), needed, exact, nullptr));
            }
            else {
                data_ = static_cast<T*>(detail::arrayGrow(data_, size_, &capacity_, sizeof(T), needed, exact, &relocate));
            }
        }
        void destroyAll() noexcept {
            if constexpr (!__is_trivially_copyable(T)) {
                for (size_t i = 0; i < size_; ++i) { data_[i].~T(); }
            }
        }
        /// [at, size_) 를 n 칸 뒤로 밀어 [at, at + n) 를 초기화 안 된 자리로 비웁니다(용량은 이미 있음).
        void openGap(size_t at, size_t n) {
            if constexpr (__is_trivially_copyable(T)) {
                detail::arrayMove(data_ + at + n, data_ + at, (size_ - at) * sizeof(T));
            }
            else {
                for (size_t i = size_; i-- > at;) {
                    new (detail::ArrayPlace{}, data_ + i + n) T(static_cast<T&&>(data_[i]));
                    data_[i].~T();
                }
            }
        }
        T* insertMoved(const T* pos, T* values, size_t n) {
            const size_t at = size_t(pos - data_);
            if (size_t(size_) + n > capacity_) { grow(size_t(size_) + n, false); }
            openGap(at, n);
            for (size_t i = 0; i < n; ++i) { new (detail::ArrayPlace{}, data_ + at + i) T(static_cast<T&&>(values[i])); }
            size_ += uint32_t(n);
            return data_ + at;
        }

        T* data_ = nullptr;
        uint32_t size_ = 0;
        uint32_t capacity_ = 0;
    };

}

#endif
