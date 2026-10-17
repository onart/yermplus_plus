#ifndef YR_SIMD_OPS_H_
#define YR_SIMD_OPS_H_

// vec4 가 쓰는 4칸 연산. 모두 float 배열(주소)을 받습니다.
//
//   add4(out, a, b)   out[i] = a[i] + b[i]
//
// 포인터는 16바이트 정렬된 4칸(vec4::entry)입니다. out 은 입력과 같은 자리여도 됩니다(제자리).
// SIMD 판은 함수 안에서 주소를 레지스터 타입으로 재해석해 load·store 하고, 연산이 이어지면 컴파일러가 가운데 load·store 를
// 지워 사용 시작에 load, 끝에 store 만 남습니다(16바이트 정렬 4칸에서 측정으로 확인. 12바이트 vec3 는 그렇게 안 되어 스칼라로 둠).
//
// 판은 컴파일 시간에 고릅니다(yr_hardware.h 의 표식).
//   YR_SIMD_SSE2  yr_simd_ops_sse2.h    x86-64, 웹(wasm SIMD128)
//   그 밖          yr_simd_ops_scalar.h  intrinsic·인라인 어셈 없는 판(웹 SIMD 끔 등)
// 판이 달라도 결과는 같습니다. 단 rcp4·rsqrt4 는 SIMD 판에서 근사(상대 오차 3e-7 이하)입니다.
// 모든 함수는 inline 이라 단계별 cpp(<모듈>_<단계>.cpp)에서는 포함하지 마십시오(yr_hardware.h 참고).

#include "../core/yr_hardware.h"
#include <cstdint>

namespace yr {

    /// swizzle 의 칸 이름.
    enum class Swizzle : uint8_t { X = 0, Y = 1, Z = 2, W = 3 };
}

#if defined(YR_SIMD_SSE2)
#   include "yr_simd_ops_sse2.h"
#else
#   include "yr_simd_ops_scalar.h"
#endif

#endif // YR_SIMD_OPS_H_
