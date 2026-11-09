#ifndef YR_BIGINT_H_
#define YR_BIGINT_H_

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <type_traits>

namespace yr {

    class BigInt;
    struct BigIntDivMod;

    /// 크기 제한이 없는 정수(spec-16 G). 파이썬 int 처럼 값이 자라는 대로 자리를 늘립니다.
    ///
    /// 저장: 부호 + 크기(2의 보수 규약 없음), 32비트 자리, 앞쪽 0 자리는 늘 잘라 냄. 0 은 자리 수 0·부호 양.
    /// - 2자리(64비트) 이하는 객체 안에만 있고 할당이 없습니다.
    /// - 힙이 한 번 잡히면 자리 전부가 힙에 있고, 객체 안 두 칸은 하위 64비트 사본입니다(연산마다 맞춤).
    ///   그래서 low64() 는 분기 없이 객체 안을 그대로 읽습니다. 용량은 1.5배 이상으로 늘고 줄지 않습니다.
    /// - 복사는 깊은 복사, 이동은 포인터만 옮깁니다(옮겨진 쪽은 0). 공유가 필요하면 SharedPtr 로 드러냅니다.
    /// - 객체 하나를 여러 스레드가 함께 고치지 않습니다. 공유 상태는 없습니다.
    ///
    /// 나눗셈은 C++ 규약입니다: 몫은 0 쪽 버림, 나머지 부호는 나뉘는 수 부호(|r| < |b|).
    ///
    /// **오류 상태**(isError()): 할당 실패·잘못된 10진 문자열·0 으로 나누기에서 생깁니다. 생길 때 YR_DEBUG_ALERT 한 번.
    /// 오류 값이 들어간 연산은 알림 없이 오류를 냅니다(NaN 처럼 퍼짐). 비교 6종은 오류가 끼면 모두 false(`!=` 도 false).
    /// 꺼내기는 low64()·toInt64() 가 0, fitsInt64() 가 false, toDouble() 이 NaN, toDecimal() 이 "nan".
    ///
    /// 곱은 학교식, 두 수 모두 KARATSUBA_LIMBS 자리 이상이면 Karatsuba(임시 공간은 한 번에 잡아 재귀에 나눔).
    /// 나눗셈은 Knuth 알고리즘 D(한 자리 제수는 빠른 길). 10진 변환은 10^9 단위 O(n²).
    class BigInt {
    public:
        /// 두 수 모두 이 자리(32비트) 수 이상일 때 Karatsuba. win 측정(tests/unit/bigint bench)에서 24~32 가 가장 빨랐고
        /// 32 자리에서 학교식과 같음, 그 위로 T=40 보다 3~10% 빠름.
        static constexpr uint32_t KARATSUBA_LIMBS = 32;

        BigInt() : heap_(nullptr), size_(0), cap_(0), sign_(POS) { lo_[0] = 0; lo_[1] = 0; }
        BigInt(int64_t v);
        BigInt(uint64_t v);
        /// int·long·unsigned 같은 나머지 정수(리터럴 포함)는 부호대로 위 둘로 넘깁니다.
        template<class I, std::enable_if_t<std::is_integral_v<I> && !std::is_same_v<I, bool> &&
            !std::is_same_v<I, int64_t> && !std::is_same_v<I, uint64_t>, int> = 0>
        BigInt(I v) : BigInt(std::conditional_t<std::is_signed_v<I>, int64_t, uint64_t>(v)) {}
        ~BigInt();
        BigInt(const BigInt& o);
        BigInt(BigInt&& o) noexcept;
        BigInt& operator=(const BigInt& o);
        BigInt& operator=(BigInt&& o) noexcept;

        /// 10진 문자열. 앞 `-` 하나 허용(그 밖 기호·공백 없음), 앞쪽 0 허용. 비었거나 숫자가 아닌 글자면 오류 + 알림.
        static BigInt fromDecimal(std::string_view s);

        /// 크기(절댓값)의 하위 64비트. 오류면 0.
        uint64_t low64() const { uint64_t v; std::memcpy(&v, lo_, 8); return v; }
        /// int64 에 그대로 드는지. 오류면 false.
        bool fitsInt64() const;
        /// fitsInt64() 면 그 값, 아니면 값 mod 2^64 를 부호 있게 읽은 것(부호를 붙인 low64 의 감싸기). 오류면 0.
        int64_t toInt64() const;
        /// 가장 가까운 double(짝수 쪽 반올림), 넘치면 ±inf, 오류면 NaN.
        double toDouble() const;
        /// 10진 문자열(음수면 앞 `-`). 오류면 "nan".
        std::string toDecimal() const;

        bool isError() const { return sign_ == ERR; }
        /// 32비트 자리 수(0 은 0, 오류는 0).
        uint32_t limbCount() const { return size_; }

        BigInt operator-() const;
        BigInt& operator+=(const BigInt& b);
        BigInt& operator-=(const BigInt& b);
        BigInt& operator*=(const BigInt& b);
        BigInt& operator/=(const BigInt& b);
        BigInt& operator%=(const BigInt& b);

        friend BigInt operator+(const BigInt& a, const BigInt& b);
        friend BigInt operator-(const BigInt& a, const BigInt& b);
        friend BigInt operator*(const BigInt& a, const BigInt& b);
        friend BigInt operator/(const BigInt& a, const BigInt& b);
        friend BigInt operator%(const BigInt& a, const BigInt& b);
        friend BigIntDivMod divmod(const BigInt& a, const BigInt& b);
        friend BigInt abs(const BigInt& a);
        /// 제곱해 가며. pow(x, 0) = 1(0^0 도 1).
        friend BigInt pow(const BigInt& base, uint64_t exp);

        friend bool operator==(const BigInt& a, const BigInt& b);
        friend bool operator!=(const BigInt& a, const BigInt& b);
        friend bool operator<(const BigInt& a, const BigInt& b);
        friend bool operator<=(const BigInt& a, const BigInt& b);
        friend bool operator>(const BigInt& a, const BigInt& b);
        friend bool operator>=(const BigInt& a, const BigInt& b);

    private:
        friend class BigIntKernel;
        enum Sign : uint8_t { POS = 0, NEG = 1, ERR = 2 };

        uint32_t lo_[2];      // 힙이 없으면 값 자체, 있으면 하위 두 자리 사본(없는 자리는 0)
        uint32_t* heap_;      // 있으면 자리 전부(size_ 개)
        uint32_t size_;       // 자리 수
        uint32_t cap_;        // heap_ 의 자리 용량(없으면 0)
        uint8_t sign_;        // Sign
    };

    /// divmod 결과: a = quot·b + rem.
    struct BigIntDivMod {
        BigInt quot;
        BigInt rem;
    };

    // 이름공간에서 바로 부를 수 있게(yr::pow 등) 다시 선언.
    BigIntDivMod divmod(const BigInt& a, const BigInt& b);
    BigInt abs(const BigInt& a);
    BigInt pow(const BigInt& base, uint64_t exp);

#if defined(YR_BIGINT_TEST_HOOKS)
    namespace detail {
        /// 시험용 갈래: 0 이 아니면 그 번째 할당(1부터)이 실패합니다. 할당마다 bigintAllocCount 가 오릅니다.
        extern uint64_t bigintAllocFailAt;
        extern uint64_t bigintAllocCount;
        /// 시험·측정용: 0 이 아니면 KARATSUBA_LIMBS 대신 이 값.
        extern uint32_t bigintKaratsubaLimbs;
        /// Knuth D 에서 몫 추정을 줄인 횟수·되더한 횟수(시험이 보정 길을 실제로 탔는지 봄).
        extern uint64_t bigintKnuthAdjust;
        extern uint64_t bigintKnuthAddBack;
    }
#endif

} // namespace yr

#endif
