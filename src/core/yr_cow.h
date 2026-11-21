#ifndef YR_COW_H_
#define YR_COW_H_

// 쓰기 시 복사 감싸개(spec-25 CW) — 컨테이너들의 Own::COW 판이 물려받습니다(지금은 Array 만 — CowArray, yr_array.h).
// 소유 꼴의 짝: yr_unique.h·yr_shared.h·yr_deep_copy.h.

#include <cstddef>
#include <cstdint>

namespace yr::detail {
    /// 쓰기 시 복사 감싸개(spec-25 CW) — 컨테이너들의 COW 판이 물려받습니다. 복사는 상태 칸 복사 + 참조 수 올림, 소멸·대입은 내림
    /// (0 이면 Base 가 해제), 쓰기는 edit() 만입니다(공유 중이면 Base::clone() 으로 떼어 냄). 읽기는 const 만 — Base 는 private 으로
    /// 물려받아 비 const API 를 가리고, *·->·get() 이 const Base& 를 줍니다. 참조 수는 비원자(한 스레드 — 여러 스레드 판은 필요할 때 따로).
    ///
    /// Base 가 갖출 것(protected 면 됨):
    ///   uint32_t* cowRefs() const noexcept;  할당 머리의 참조 수(할당이 없으면 nullptr). 새 할당은 1 로 시작합니다.
    ///   Base cowShare() const noexcept;      같은 할당을 가리키는 상태 칸 사본(참조 수는 건드리지 않음 — Cow 가 올림).
    ///   void cowForget() noexcept;           해제하지 않고 빈 상태로(다른 소유자가 남았을 때).
    ///   Base clone() const;                  깊은 복사(새 할당, 참조 수 1).
    ///   void swap(Base&) noexcept;           상태 칸 교환(Cow::swap 이 부름 — public 이어도 됨).
    /// 그 밖에 기본·이동 생성, 이동 대입. begin·end·size·empty·operator[] 는 Cow 쪽 같은 이름을 부를 때만 있으면 됩니다.
    template<class Base>
    class Cow : private Base {
    public:
        using Base::Base;
        Cow() noexcept = default;
        Cow(const Cow& o) noexcept : Base(o.Base::cowShare()) {
            if (uint32_t* r = Base::cowRefs()) { ++*r; }
        }
        Cow(Cow&& o) noexcept : Base(static_cast<Base&&>(o)) {}
        /// 본체(edit() 로 얻어 채운 것 등)를 넘겨받습니다.
        Cow(Base&& o) noexcept : Base(static_cast<Base&&>(o)) {}
        Cow& operator=(const Cow& o) noexcept {
            if (this != &o) {
                if (uint32_t* r = o.Base::cowRefs()) { ++*r; }   // 같은 할당이어도 먼저 올리므로 0 을 거치지 않습니다
                if (uint32_t* r = Base::cowRefs()) {
                    if (--*r != 0) { Base::cowForget(); }
                }
                Base::operator=(o.Base::cowShare());
            }
            return *this;
        }
        Cow& operator=(Cow&& o) noexcept {
            if (this != &o) {
                if (uint32_t* r = Base::cowRefs()) {
                    if (--*r != 0) { Base::cowForget(); }
                }
                Base::operator=(static_cast<Base&&>(o));
            }
            return *this;
        }
        ~Cow() {
            if (uint32_t* r = Base::cowRefs()) {
                if (--*r != 0) { Base::cowForget(); }
            }
        }

        /// 쓰기용 본체. 혼자 쥐고 있으면 그대로, 공유 중이면 깊은 복사로 떼어 낸 뒤 돌려줍니다. 포인터는 이 객체를 다음에 복사·대입·
        /// 소멸할 때까지만 씁니다. 할당 실패는 Base 의 꼴을 따릅니다(Array 는 arrayGrow 가 알림 뒤 중단하므로 nullptr 가 나오지 않음).
        Base* edit() {
            uint32_t* r = Base::cowRefs();
            if (r && *r > 1) {
                Base c = Base::clone();
                --*r;
                Base::cowForget();
                Base::operator=(static_cast<Base&&>(c));
            }
            return this;
        }

        const Base& get() const noexcept { return *this; }
        const Base& operator*() const noexcept { return *this; }
        const Base* operator->() const noexcept { return this; }
        /// 같은 할당을 쥔 소유자 수(할당이 없으면 0).
        uint32_t useCount() const noexcept {
            const uint32_t* r = Base::cowRefs();
            return r ? *r : 0;
        }
        /// 자주 쓰는 읽기는 바로(나머지는 -> 로).
        auto begin() const noexcept { return Base::begin(); }
        auto end() const noexcept { return Base::end(); }
        size_t size() const noexcept { return Base::size(); }
        bool empty() const noexcept { return Base::empty(); }
        template<class I>
        decltype(auto) operator[](const I& i) const noexcept { return Base::operator[](i); }
        /// 상태 칸 교환(소유자 수는 그대로 맞음).
        void swap(Cow& o) noexcept { Base::swap(static_cast<Base&>(o)); }
    };
}

#endif // YR_COW_H_
