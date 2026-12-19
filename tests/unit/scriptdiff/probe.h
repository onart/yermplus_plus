#ifndef YR_SCRIPTDIFF_PROBE_H_
#define YR_SCRIPTDIFF_PROBE_H_

// unit/scriptdiff(spec-51 JR6a) 기록 모듈 probe. 원본(units/diff)이 `use probe;` 로 부르고, 굽기 판은 생성기가 이 헤더의 스텁으로
// 이 함수를 바로 부르며, 해석 판은 시험의 손 표(같은 함수의 연결 함수)로 부릅니다. 부른 차례·꼬리표·값(float 는 비트)을 한 줄씩 적습니다.

#include <cstdint>

namespace probe {
    void i32(int32_t tag, int32_t v);
    void u32(int32_t tag, uint32_t v);
    void f32(int32_t tag, float v);
}

#endif // YR_SCRIPTDIFF_PROBE_H_
