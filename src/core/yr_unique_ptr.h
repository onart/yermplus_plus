#ifndef YR_UNIQUE_PTR_H_
#define YR_UNIQUE_PTR_H_

#include "yr_unique.h"

namespace yr {

    /// Unique 의 포인터 경우. new 로 만든 U 하나를 소유하고 delete 로 해제합니다(std::unique_ptr<U> 에 해당).
    /// 배열과 사용자 삭제자는 없습니다.
    template<class U>
    class UniquePtr : public Unique<UniquePtr<U>, U*> {
        using Base = Unique<UniquePtr<U>, U*>;
        friend Base;
    public:
        static constexpr U* NONE = nullptr;
        static constexpr bool RELEASABLE = true;

        using Base::Base;
        U* operator->() const { return this->get(); }
        U& operator*() const { return *this->get(); }
    private:
        void disposeValue() { delete this->get(); }
    };
}

#endif // YR_UNIQUE_PTR_H_
