#ifndef YR_DEQUE_H_
#define YR_DEQUE_H_

// 양끝 줄(spec-24 SD 3+5, std::deque 대신). 양끝 넣기·빼기 O(1), 첨자 O(1).
//
//   Deque<T>                         = Deque<T, DequeLayout::RING>: 한 덩이 원형 배열(2 의 거듭제곱 용량). 자랄 때 원소가 옮겨짐
//                                      (yr_deque.cpp 의 핵심이 차례대로 펴서 옮김 — Array 와 같은 옮김 함수).
//   Deque<T, DequeLayout::CHUNKED>   고정 크기 덩이들의 목록(덩이 포인터는 링 Deque). 양끝에 넣고 빼도 다른 원소 자리는 그대로 —
//                                      원소를 가리키는 포인터·뷰를 들고 있는 자리용. 중간 erase 는 둘 다 뒤 원소를 당김(그 뒤 자리는 바뀜).
//   DeepCopyDeque<T, L>              = Deque<T, L, Own::DEEP_COPY>: 복사 생성·대입이 깊은 복사. 기본은 unique(이동만, clone()).
//
// 꼴(transform 과 같음): 클래스는 한 벌이고, 판마다 다른 것은 저장 칸(detail::DequeStorage<T, L>)만 특수화합니다. i 번째 자리·자람·
// 양끝 덩이 처리처럼 판에 따라 다른 몇 군데는 if constexpr 로 가릅니다.
// 반복자는 번호 기반(Iterator{줄, i}) — std 알고리즘에는 넘기지 않습니다(고리로).

#include <cstddef>
#include <cstdint>

#include "yr_array.h"
#include "yr_pair.h"
#include "yr_deep_copy.h"
#include "yr_tmp.h"

namespace yr {

    enum class DequeLayout : uint8_t { RING, CHUNKED };

    template<class T, DequeLayout L = DequeLayout::RING, Own O = Own::UNIQUE>
    class Deque;

    namespace detail {
        /// 링을 용량 needed 이상(2 의 거듭제곱, 처음 8)으로 다시 잡고 원소를 차례대로 [0, size) 에 펴서 옮김. 새 자료.
        void* dequeGrow(void* data, uint32_t head, uint32_t size, uint32_t* capacity, size_t elementSize, size_t needed, ArrayRelocate relocate);

        template<class T, DequeLayout L> struct DequeStorage;
        template<class T>
        struct DequeStorage<T, DequeLayout::RING> {
            T* data = nullptr;
            uint32_t head = 0;
            uint32_t size = 0;
            uint32_t capacity = 0;
        };
        template<class T>
        struct DequeStorage<T, DequeLayout::CHUNKED> {
            /// 덩이 하나의 원소 수(2 의 거듭제곱, 덩이 약 512 바이트·최소 8).
            static constexpr uint32_t blockCount() noexcept {
                uint32_t n = 8;
                while (n * sizeof(T) < 512) { n *= 2; }
                return n;
            }
            static constexpr uint32_t B = blockCount();
            Deque<T*> blocks;
            /// 첫 덩이 안에서 첫 원소의 자리.
            uint32_t offset = 0;
            uint32_t size = 0;
        };

        template<class D, class T>
        class DequeIterator {
        public:
            DequeIterator(D* d, uint32_t i) noexcept : d_(d), i_(i) {}
            T& operator*() const noexcept { return (*d_)[i_]; }
            T* operator->() const noexcept { return &(*d_)[i_]; }
            DequeIterator& operator++() noexcept {
                ++i_;
                return *this;
            }
            bool operator==(const DequeIterator& o) const noexcept { return i_ == o.i_; }
            bool operator!=(const DequeIterator& o) const noexcept { return i_ != o.i_; }
            uint32_t index() const noexcept { return i_; }
        private:
            D* d_;
            uint32_t i_;
        };
    }

    template<class T, DequeLayout L>
    class Deque<T, L, Own::UNIQUE> {
        static constexpr bool RING = L == DequeLayout::RING;
    public:
        using Iterator = detail::DequeIterator<Deque, T>;
        using ConstIterator = detail::DequeIterator<const Deque, const T>;

        Deque() noexcept = default;
        Deque(const Deque&) = delete;
        Deque& operator=(const Deque&) = delete;
        Deque(Deque&& o) noexcept : s_(static_cast<detail::DequeStorage<T, L>&&>(o.s_)) { o.s_ = detail::DequeStorage<T, L>{}; }
        Deque& operator=(Deque&& o) noexcept {
            if (this != &o) {
                release();
                s_ = static_cast<detail::DequeStorage<T, L>&&>(o.s_);
                o.s_ = detail::DequeStorage<T, L>{};
            }
            return *this;
        }
        ~Deque() { release(); }

        size_t size() const noexcept { return s_.size; }
        bool empty() const noexcept { return s_.size == 0; }
        T& operator[](size_t i) noexcept { return *at(i); }
        const T& operator[](size_t i) const noexcept { return *const_cast<Deque*>(this)->at(i); }
        T& front() noexcept { return *at(0); }
        const T& front() const noexcept { return (*this)[0]; }
        T& back() noexcept { return *at(s_.size - 1); }
        const T& back() const noexcept { return (*this)[s_.size - 1]; }
        Iterator begin() noexcept { return Iterator(this, 0); }
        Iterator end() noexcept { return Iterator(this, s_.size); }
        ConstIterator begin() const noexcept { return ConstIterator(this, 0); }
        ConstIterator end() const noexcept { return ConstIterator(this, s_.size); }

        template<class... Args>
        T& emplaceBack(Args&&... args) {
            if constexpr (RING) {
                if (s_.size == s_.capacity) { grow(); }
            }
            else {
                if (s_.offset + s_.size == s_.blocks.size() * s_.B) { s_.blocks.pushBack(newBlock()); }
            }
            T* p = new (detail::ArrayPlace{}, at(s_.size)) T(static_cast<Args&&>(args)...);
            ++s_.size;
            return *p;
        }
        template<class... Args>
        T& emplaceFront(Args&&... args) {
            if constexpr (RING) {
                if (s_.size == s_.capacity) { grow(); }
                s_.head = (s_.head + s_.capacity - 1) & (s_.capacity - 1);
            }
            else {
                if (s_.offset == 0) {
                    s_.blocks.pushFront(newBlock());
                    s_.offset = s_.B;
                }
                --s_.offset;
            }
            ++s_.size;
            return *new (detail::ArrayPlace{}, at(0)) T(static_cast<Args&&>(args)...);
        }
        void pushBack(T&& v) { emplaceBack(static_cast<T&&>(v)); }
        void pushBack(const T& v) {
            T copy(v);   // v 가 이 줄의 원소일 수 있음(링은 자라면 옮겨짐)
            emplaceBack(static_cast<T&&>(copy));
        }
        void pushFront(T&& v) { emplaceFront(static_cast<T&&>(v)); }
        void pushFront(const T& v) {
            T copy(v);
            emplaceFront(static_cast<T&&>(copy));
        }
        void popFront() noexcept {
            at(0)->~T();
            --s_.size;
            if constexpr (RING) { s_.head = (s_.head + 1) & (s_.capacity - 1); }
            else {
                ++s_.offset;
                if (s_.size == 0) { dropBlocks(); }
                else if (s_.offset == s_.B) {
                    detail::arrayFree(s_.blocks.front());
                    s_.blocks.popFront();
                    s_.offset = 0;
                }
            }
        }
        void popBack() noexcept {
            at(s_.size - 1)->~T();
            --s_.size;
            if constexpr (!RING) {
                if (s_.size == 0) { dropBlocks(); }
                else if ((s_.offset + s_.size) % s_.B == 0) {
                    detail::arrayFree(s_.blocks.back());
                    s_.blocks.popBack();
                }
            }
        }
        void clear() noexcept {
            if constexpr (!__is_trivially_copyable(T)) {
                for (uint32_t i = 0; i < s_.size; ++i) { at(i)->~T(); }
            }
            s_.size = 0;
            if constexpr (RING) { s_.head = 0; }
            else { dropBlocks(); }
        }
        /// i 번째를 빼고 뒤 원소를 당깁니다(그 뒤 원소 자리는 바뀜). 다음 원소의 반복자.
        Iterator erase(Iterator it) noexcept {
            const uint32_t i = it.index();
            for (uint32_t k = i; k + 1 < s_.size; ++k) { *at(k) = static_cast<T&&>(*at(k + 1)); }
            popBack();
            return Iterator(this, i);
        }
        Deque clone() const {
            Deque r;
            for (uint32_t i = 0; i < s_.size; ++i) { r.emplaceBack(detail::cloneOf((*this)[i])); }
            return r;
        }
        void swap(Deque& o) noexcept {
            Deque t(static_cast<Deque&&>(o));
            o = static_cast<Deque&&>(*this);
            *this = static_cast<Deque&&>(t);
        }

    private:
        /// i 번째 원소 자리(초기화 안 된 자리일 수도 있음 — 넣을 때).
        T* at(size_t i) noexcept {
            if constexpr (RING) { return &s_.data[(s_.head + i) & (s_.capacity - 1)]; }
            else {
                const size_t j = s_.offset + i;
                return &s_.blocks[j / s_.B][j % s_.B];
            }
        }
        static void relocate(void* dst, void* src, size_t n) {
            T* d = static_cast<T*>(dst);
            T* s = static_cast<T*>(src);
            for (size_t i = 0; i < n; ++i) {
                new (detail::ArrayPlace{}, d + i) T(static_cast<T&&>(s[i]));
                s[i].~T();
            }
        }
        /// 링: 용량을 두 배로(원소를 차례대로 펴서 옮김).
        void grow() {
            if constexpr (__is_trivially_copyable(T)) {
                s_.data = static_cast<T*>(detail::dequeGrow(s_.data, s_.head, s_.size, &s_.capacity, sizeof(T), size_t(s_.size) + 1, nullptr));
            }
            else {
                s_.data = static_cast<T*>(detail::dequeGrow(s_.data, s_.head, s_.size, &s_.capacity, sizeof(T), size_t(s_.size) + 1, &relocate));
            }
            s_.head = 0;
        }
        /// 덩이: 빈 덩이(원소 B 개 자리, 초기화 안 됨).
        static T* newBlock() {
            uint32_t capacity = 0;
            return static_cast<T*>(detail::arrayGrow(nullptr, 0, &capacity, sizeof(T), detail::DequeStorage<T, L>::B, true, nullptr));
        }
        /// 덩이: 남은 덩이를 모두 돌려줌(원소는 이미 부숨).
        void dropBlocks() noexcept {
            while (!s_.blocks.empty()) {
                detail::arrayFree(s_.blocks.back());
                s_.blocks.popBack();
            }
            s_.offset = 0;
        }
        void release() noexcept {
            clear();
            if constexpr (RING) { detail::arrayFree(s_.data); }
        }

        detail::DequeStorage<T, L> s_;
    };

    /// 깊은 복사 판: unique 판에 복사 생성·대입(원소마다 cloneOf)을 더합니다(detail::DeepCopy, yr_deep_copy.h).
    template<class T, DequeLayout L>
    class Deque<T, L, Own::DEEP_COPY> : public detail::DeepCopy<Deque<T, L, Own::UNIQUE>> {
        using Base = detail::DeepCopy<Deque<T, L, Own::UNIQUE>>;
    public:
        using Base::Base;
        using Base::operator=;
    };

    template<class T, DequeLayout L = DequeLayout::RING>
    using DeepCopyDeque = Deque<T, L, Own::DEEP_COPY>;

}

#endif
