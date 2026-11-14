// SharedPtr 다형(spec-20 R) 컴파일 실패 시험. build.bat 이 CASE 를 하나씩 켜고 컴파일이 실패하는지 봅니다(CASE=0 은 되어야 함).
//   1 비다형(표시 없음)의 업캐스트            2 뿌리 비다형 + 아래에서 다형(머리 헤더 판으로 못 바꿈)
//   3 판 3 표시가 한쪽만                      4 비다형 opt-in 의 다운캐스트
//   5 WEAK = false 에서 약한 참조            6 판 3 표시가 기반에만(파생은 판 2)

#include "yr_shared_ptr.h"

using namespace yr;

struct P { int x = 0; };
struct Q : P { int y = 0; };
struct CB { int a = 0; };
struct CD : CB { int b = 0; };
template<> struct yr::SharedPtrCastable<CB> : std::true_type {};
template<> struct yr::SharedPtrCastable<CD> : std::true_type {};
struct PolyFromCast : CB { virtual ~PolyFromCast() {} };
struct OB { virtual ~OB() {} };
struct OC : OB {};
template<> struct yr::SharedPtrBlockLayout<OB> : std::true_type {};
struct HB { virtual ~HB() {} };
struct HD : HB {};
template<> struct yr::SharedPtrBlockLayout<HD> : std::true_type {};

int main() {
#if CASE == 0
    SharedPtr<CB> ok1 = makeShared<CD>();
    SharedPtr<HB> ok2 = makeShared<HB>();
    (void)ok1; (void)ok2;
#elif CASE == 1
    SharedPtr<P> p = makeShared<Q>();
#elif CASE == 2
    SharedPtr<CB> p = makeShared<PolyFromCast>();
#elif CASE == 3
    SharedPtr<OB> p = makeShared<OC>();
#elif CASE == 4
    SharedPtr<CB> p = makeShared<CD>();
    SharedPtr<CD> d = sharedDowncast<CD>(p);
#elif CASE == 5
    SharedPtr<CB> p = makeShared<CB>();
    WeakPtr<CB> w(p);
#elif CASE == 6
    SharedPtr<HB> p = makeShared<HD>();
#endif
    return 0;
}
