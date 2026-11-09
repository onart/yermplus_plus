#ifndef YR_TYPE_ID_H_
#define YR_TYPE_ID_H_

// 타입 번호(RTTI 없이). 타입마다 함수 안 정적 변수의 주소입니다. inline 함수의 정적 변수는 한 프로그램에 하나라서
// 번역 단위가 달라도 같은 값입니다. 공유 라이브러리 경계를 넘으면 모듈마다 따로 생길 수 있지만, 이 엔진은 정적 링크
// (android 는 .so 하나)라 한 프로그램 = 한 모듈입니다. 실행마다 값이 달라지므로 저장하지 않습니다.
//
//     if (typeId<Spin>() == part->typeId) { ... }

#include <cstddef>

namespace yr {

    template<class T> inline size_t typeId() {
        static T* p{};
        return reinterpret_cast<size_t>(&p);
    }
}

#endif // YR_TYPE_ID_H_
