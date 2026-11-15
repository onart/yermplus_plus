#ifndef YR_DEEP_COPY_H_
#define YR_DEEP_COPY_H_

// 깊은 복사 감싸개(spec-24 SD 3+5) — 컨테이너들의 Own::DEEP_COPY 판이 물려받습니다. 소유 꼴의 짝: yr_unique.h·yr_shared.h·yr_cow.h.

namespace yr::detail {
    /// UNIQUE 판 컨테이너 Base 에 복사 생성·대입(Base::clone())을 더하는 감싸개 — 컨테이너들의 DEEP_COPY 판이 물려받습니다.
    /// Base 의 생성자·대입(초기화 목록 등)은 그대로 쓰고, Base 에서 이동으로 옮겨 올 수 있습니다.
    template<class Base>
    class DeepCopy : public Base {
    public:
        using Base::Base;
        using Base::operator=;
        DeepCopy() noexcept = default;
        DeepCopy(const DeepCopy& o) : Base(o.Base::clone()) {}
        DeepCopy(DeepCopy&& o) noexcept : Base(static_cast<Base&&>(o)) {}
        DeepCopy(Base&& o) noexcept : Base(static_cast<Base&&>(o)) {}
        DeepCopy& operator=(const DeepCopy& o) {
            if (this != &o) { Base::operator=(o.Base::clone()); }
            return *this;
        }
        DeepCopy& operator=(DeepCopy&& o) noexcept {
            Base::operator=(static_cast<Base&&>(o));
            return *this;
        }
        DeepCopy& operator=(Base&& o) noexcept {
            Base::operator=(static_cast<Base&&>(o));
            return *this;
        }
    };
}

#endif // YR_DEEP_COPY_H_
