#include "yr_hardware.h"

#if defined(YR_SIMD_X86_DISPATCH)
#   if defined(_MSC_VER)
#       include <intrin.h>
#   else
#       include <cpuid.h>
#   endif
#endif

namespace yr {

#if defined(YR_SIMD_X86_DISPATCH)
    namespace {
        struct CpuidRegs { uint32_t eax, ebx, ecx, edx; };

        CpuidRegs cpuid(uint32_t leaf, uint32_t subleaf) {
#   if defined(_MSC_VER)
            int r[4];
            __cpuidex(r, int(leaf), int(subleaf));
            return { uint32_t(r[0]), uint32_t(r[1]), uint32_t(r[2]), uint32_t(r[3]) };
#   else
            CpuidRegs r{};
            __cpuid_count(leaf, subleaf, r.eax, r.ebx, r.ecx, r.edx);
            return r;
#   endif
        }

        /// XCR0: 운영체제가 문맥 전환 때 저장해 주는 레지스터 상태. CPUID 의 OSXSAVE 가 켜져 있을 때만 부릅니다.
        uint64_t readXcr0() {
#   if defined(_MSC_VER)
            return _xgetbv(0);
#   else
            uint32_t lo = 0, hi = 0;
            __asm__ volatile("xgetbv" : "=a"(lo), "=d"(hi) : "c"(0));
            return (uint64_t(hi) << 32) | lo;
#   endif
        }

        constexpr bool bit(uint32_t v, int b) { return (v >> b) & 1u; }

        SimdLevel detectX86() {
            const uint32_t maxLeaf = cpuid(0, 0).eax;
            const CpuidRegs f1 = cpuid(1, 0);
            // x86-64 는 SSE2 가 필수입니다. 단계는 아래로부터 끊기지 않게 올라갑니다.
            if (!bit(f1.ecx, 0)) { return SimdLevel::SSE2; }
            if (!bit(f1.ecx, 9)) { return SimdLevel::SSE3; }
            if (!bit(f1.ecx, 19)) { return SimdLevel::SSSE3; }
            if (!bit(f1.ecx, 20)) { return SimdLevel::SSE4_1; }
            // AVX 는 CPU 가 지원하고(28) 운영체제가 XSAVE 를 켰고(27) XMM·YMM 상태를 저장해 줘야(XCR0 비트 1·2) 씁니다.
            const bool osYmm = bit(f1.ecx, 27) && (readXcr0() & 0x6) == 0x6;
            if (!bit(f1.ecx, 28) || !osYmm) { return SimdLevel::SSE4_2; }
            const bool avx2 = maxLeaf >= 7 && bit(cpuid(7, 0).ebx, 5);
            const bool fma = bit(f1.ecx, 12);
            if (!avx2 || !fma) { return SimdLevel::AVX; }
            return SimdLevel::AVX2;
        }
    }
#endif

    namespace detail {
        HardwareInfo detectHardware() {
            HardwareInfo info;
#if defined(YR_SIMD_X86_DISPATCH)
            info.simd = detectX86();
#elif defined(YR_SIMD_SSE2)
            info.simd = SimdLevel::SSE2;   // 웹: SSE2 intrinsic → wasm SIMD128
#elif defined(YR_SIMD_NEON)
            info.simd = SimdLevel::NEON;
#else
            info.simd = SimdLevel::NONE;
#endif
            return info;
        }
    }
}
