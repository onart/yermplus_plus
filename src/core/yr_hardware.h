#ifndef YR_HARDWARE_H_
#define YR_HARDWARE_H_

// 실행 중인 기기의 하드웨어 정보. 프로그램이 올라올 때(정적 초기화) 한 번 판정하고, Context::hardware 로 읽습니다.
// 다른 번역 단위의 정적 초기화 안에서는 아직 판정 전일 수 있으니 읽지 마십시오.
//
// SIMD 는 두 계열만 다룹니다.
//   x86-64: SSE2 는 무조건 씁니다. 그 위(SSE3 ~ AVX2)는 판정 결과를 보고 런타임에 고릅니다.
//           단계별 구현은 <모듈>_<단계>.cpp(예: yr_simd_avx2.cpp)에 두면 CMake 가 그 단계 플래그로 컴파일합니다.
//           그런 파일은 자기 안의 함수와 intrinsic 만 쓰십시오. 공용 헤더의 inline 함수·템플릿을 쓰면 그 단계로
//           컴파일된 사본이 링크에서 대표로 뽑혀 낮은 단계 CPU 에서 죽을 수 있습니다(ODR).
//   ARM64:  NEON 은 필수라 무조건 씁니다.
// 웹(wasm)은 emscripten 이 SSE2 intrinsic 을 wasm SIMD128 로 옮겨 주므로 x86-64 의 무조건 경로(SSE2)를 그대로 씁니다.
//
// 컴파일 시간 표식:
//   YR_SIMD_SSE2         SSE2 intrinsic 을 무조건 쓸 수 있음(x86-64, 웹)
//   YR_SIMD_X86_DISPATCH SSE2 위 단계를 런타임에 고를 수 있음(웹 제외 x86-64)
//   YR_SIMD_NEON         NEON 을 무조건 쓸 수 있음(ARM64)

#include <cstdint>

#if defined(__EMSCRIPTEN__)
#   if defined(__SSE2__)
#       define YR_SIMD_SSE2 1
#   endif
#elif defined(_M_X64) || defined(__x86_64__)
#   define YR_SIMD_SSE2 1
#   define YR_SIMD_X86_DISPATCH 1
#elif defined(_M_ARM64) || defined(__aarch64__)
#   define YR_SIMD_NEON 1
#endif

namespace yr {

    /// 쓸 수 있는 가장 높은 SIMD 단계. x86 계열끼리는 크기 비교(>=)가 됩니다.
    enum class SimdLevel : uint8_t {
        /// SIMD 없음(이 프로그램의 대상에서는 나오지 않는 안전망).
        NONE,
        SSE2,
        SSE3,
        SSSE3,
        SSE4_1,
        SSE4_2,
        /// AVX(운영체제가 YMM 상태를 저장해 줄 때만).
        AVX,
        /// AVX2 와 FMA 둘 다. FMA 를 쓰므로 낮은 단계와 결과 끝자리가 다를 수 있습니다.
        AVX2,
        /// ARM64 NEON(FMA 포함).
        NEON,
    };

    struct HardwareInfo {
        SimdLevel simd = SimdLevel::NONE;
    };

    namespace detail {
        /// 지금 기기를 판정합니다. Context 가 정적 초기화 때 한 번 부릅니다.
        HardwareInfo detectHardware();
    }
}

#endif // YR_HARDWARE_H_
