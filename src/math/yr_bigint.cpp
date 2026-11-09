#include "yr_bigint.h"
#include "../core/yr_log.h"

#include <cmath>
#include <cstdlib>
#include <limits>

namespace yr {

#if defined(YR_BIGINT_TEST_HOOKS)
    namespace detail {
        uint64_t bigintAllocFailAt = 0;
        uint64_t bigintAllocCount = 0;
        uint32_t bigintKaratsubaLimbs = 0;
        uint64_t bigintKnuthAdjust = 0;
        uint64_t bigintKnuthAddBack = 0;
    }
#endif

    /// BigInt 의 자리 배열 커널과 저장 관리. 연산자 본문은 부호·오류·별칭을 다루고, 크기 계산은 여기 static 함수에 맡깁니다.
    /// 배열 커널은 32비트 자리, 하위 자리가 앞. 곱은 32×32→64 하나씩이라 어느 대상에서나 이식 가능한 스칼라입니다.
    class BigIntKernel {
    public:
        // ------------------------------------------------------------ 저장
        static uint32_t* alloc(uint64_t n) {
#if defined(YR_BIGINT_TEST_HOOKS)
            ++detail::bigintAllocCount;
            if (detail::bigintAllocFailAt != 0 && detail::bigintAllocCount == detail::bigintAllocFailAt) { return nullptr; }
#endif
            return static_cast<uint32_t*>(std::malloc(size_t(n) * sizeof(uint32_t)));
        }

        static uint32_t* data(BigInt& x) { return x.heap_ ? x.heap_ : x.lo_; }
        static const uint32_t* data(const BigInt& x) { return x.heap_ ? x.heap_ : x.lo_; }

        /// 자리 n 개를 담을 수 있게 합니다(지금 자리 size_ 개는 보존). 실패하면 false(x 는 그대로).
        static bool reserve(BigInt& x, uint64_t n) {
            if (n <= x.cap_ || (x.heap_ == nullptr && n <= 2)) { return true; }
            if (n > 0xFFFFFFFFull) { return false; }
            uint64_t cap = uint64_t(x.cap_) + x.cap_ / 2;
            if (cap < n) { cap = n; }
            if (cap > 0xFFFFFFFFull) { cap = 0xFFFFFFFFull; }
            uint32_t* p = alloc(cap);
            if (p == nullptr) { return false; }
            if (x.size_ != 0) { std::memcpy(p, data(x), size_t(x.size_) * sizeof(uint32_t)); }
            std::free(x.heap_);
            x.heap_ = p;
            x.cap_ = uint32_t(cap);
            return true;
        }

        /// 오류 상태로(용량은 유지). 알림은 부르는 쪽이 생길 때만 냅니다.
        static void setError(BigInt& x) {
            x.size_ = 0;
            x.sign_ = BigInt::ERR;
            x.lo_[0] = 0;
            x.lo_[1] = 0;
        }

        /// 앞쪽 0 자리를 잘라 내고, 0 이면 부호 양, 힙이 있으면 하위 두 자리 사본을 맞춥니다.
        static void finish(BigInt& x) {
            const uint32_t* p = data(x);
            uint32_t n = x.size_;
            while (n != 0 && p[n - 1] == 0) { --n; }
            x.size_ = n;
            if (n == 0) { x.sign_ = BigInt::POS; }
            if (x.heap_ != nullptr) {
                x.lo_[0] = n > 0 ? x.heap_[0] : 0;
                x.lo_[1] = n > 1 ? x.heap_[1] : 0;
            } else if (n < 2) {
                x.lo_[1] = 0;
                if (n == 0) { x.lo_[0] = 0; }
            }
        }

        // ------------------------------------------------------------ 배열 커널
        /// |a| 와 |b| 비교(-1·0·1). 둘 다 앞쪽 0 없음.
        static int cmp(const uint32_t* a, uint32_t an, const uint32_t* b, uint32_t bn) {
            if (an != bn) { return an < bn ? -1 : 1; }
            for (uint32_t i = an; i-- > 0;) {
                if (a[i] != b[i]) { return a[i] < b[i] ? -1 : 1; }
            }
            return 0;
        }

        /// r[0..an) = a + b(an ≥ bn), 올림을 돌려줌. r 은 a 나 b 와 시작이 같아도 됨.
        static uint32_t addN(uint32_t* r, const uint32_t* a, uint32_t an, const uint32_t* b, uint32_t bn) {
            uint64_t c = 0;
            uint32_t i = 0;
            for (; i < bn; ++i) {
                c += uint64_t(a[i]) + b[i];
                r[i] = uint32_t(c);
                c >>= 32;
            }
            for (; i < an; ++i) {
                c += a[i];
                r[i] = uint32_t(c);
                c >>= 32;
            }
            return uint32_t(c);
        }

        /// r[0..an) = a − b(an ≥ bn), 빌림을 돌려줌(|a| ≥ |b| 면 0). r 은 a 나 b 와 시작이 같아도 됨.
        static uint32_t subN(uint32_t* r, const uint32_t* a, uint32_t an, const uint32_t* b, uint32_t bn) {
            uint64_t br = 0;
            uint32_t i = 0;
            for (; i < bn; ++i) {
                const uint64_t t = uint64_t(a[i]) - b[i] - br;
                r[i] = uint32_t(t);
                br = t >> 63;
            }
            for (; i < an; ++i) {
                const uint64_t t = uint64_t(a[i]) - br;
                r[i] = uint32_t(t);
                br = t >> 63;
            }
            return uint32_t(br);
        }

        /// 학교식 r[0..an+bn) = a·b. r 은 a·b 와 겹치지 않음.
        static void mulBasecase(uint32_t* r, const uint32_t* a, uint32_t an, const uint32_t* b, uint32_t bn) {
            std::memset(r, 0, size_t(bn) * sizeof(uint32_t));
            for (uint32_t i = 0; i < an; ++i) {
                const uint64_t ai = a[i];
                uint64_t c = 0;
                uint32_t* ri = r + i;
                for (uint32_t j = 0; j < bn; ++j) {
                    c += ai * b[j] + ri[j];
                    ri[j] = uint32_t(c);
                    c >>= 32;
                }
                ri[bn] = uint32_t(c);
            }
        }

        /// karatsuba(n) 가 쓰는 임시 자리 수.
        static uint64_t karatsubaScratch(uint32_t n, uint32_t t) {
            uint64_t s = 0;
            uint64_t k = n;
            while (k >= t) {
                const uint64_t h = k - k / 2;
                s += 4 * (h + 1);
                k = h + 1;
            }
            return s;
        }

        /// r[0..2n) = a·b(둘 다 n 자리, 앞쪽 0 있어도 됨). ws 는 karatsubaScratch(n) 자리.
        static void karatsuba(uint32_t* r, const uint32_t* a, const uint32_t* b, uint32_t n, uint32_t* ws, uint32_t t) {
            if (n < t) {
                mulBasecase(r, a, n, b, n);
                return;
            }
            const uint32_t m = n / 2;
            const uint32_t h = n - m;
            // z0 = a0·b0 → r[0..2m), z2 = a1·b1 → r[2m..2n)
            karatsuba(r, a, b, m, ws, t);
            karatsuba(r + 2 * m, a + m, b + m, h, ws, t);
            // z1 = (a0 + a1)(b0 + b1) − z0 − z2
            uint32_t* sa = ws;
            uint32_t* sb = ws + (h + 1);
            uint32_t* z1 = ws + 2 * (h + 1);
            uint32_t* rest = ws + 4 * (h + 1);
            sa[h] = addN(sa, a + m, h, a, m);
            sb[h] = addN(sb, b + m, h, b, m);
            karatsuba(z1, sa, sb, h + 1, rest, t);
            const uint32_t zn = 2 * (h + 1);
            subN(z1, z1, zn, r, 2 * m);
            subN(z1, z1, zn, r + 2 * m, 2 * h);
            // r[m..2n) += z1. z1 의 참값은 m+h+1 자리 안이므로 앞쪽 0 을 걷고 더함.
            uint32_t z1n = zn;
            while (z1n != 0 && z1[z1n - 1] == 0) { --z1n; }
            addN(r + m, r + m, 2 * n - m, z1, z1n);
        }

        /// mul(an, bn) 이 쓰는 임시 자리 수(an ≥ bn).
        static uint64_t mulScratch(uint32_t an, uint32_t bn, uint32_t t) {
            if (bn < t) { return 0; }
            if (an == bn) { return karatsubaScratch(bn, t); }
            uint64_t inner = karatsubaScratch(bn, t);
            const uint32_t last = an % bn;
            if (last != 0) {
                const uint64_t s = mulScratch(bn, last, t);
                if (s > inner) { inner = s; }
            }
            return 2 * uint64_t(bn) + inner;
        }

        /// r[0..an+bn) = a·b(an ≥ bn ≥ 1). r 은 a·b 와 겹치지 않음. ws 는 mulScratch(an, bn) 자리.
        /// 두 수 모두 t 자리 이상이면 Karatsuba, 한쪽이 길면 짧은 쪽 길이로 잘라 조각마다 곱해 더함.
        static void mul(uint32_t* r, const uint32_t* a, uint32_t an, const uint32_t* b, uint32_t bn, uint32_t* ws, uint32_t t) {
            if (bn < t) {
                mulBasecase(r, a, an, b, bn);
                return;
            }
            if (an == bn) {
                karatsuba(r, a, b, bn, ws, t);
                return;
            }
            std::memset(r, 0, (size_t(an) + bn) * sizeof(uint32_t));
            uint32_t* tmp = ws;
            uint32_t* ws2 = ws + 2 * size_t(bn);
            for (uint32_t off = 0; off < an; off += bn) {
                const uint32_t len = an - off < bn ? an - off : bn;
                if (len == bn) {
                    karatsuba(tmp, a + off, b, bn, ws2, t);
                } else {
                    mul(tmp, b, bn, a + off, len, ws2, t);
                }
                addN(r + off, r + off, an + bn - off, tmp, bn + len);
            }
        }

        // ------------------------------------------------------------ 부호 있는 연산(out 은 a·b 와 같아도 됨)
        /// out = a + (bsign 을 붙인 |b|).
        static void addSigned(BigInt* out, const BigInt& a, const BigInt& b, uint8_t bsign) {
            if (a.sign_ == BigInt::ERR || b.sign_ == BigInt::ERR) {
                setError(*out);
                return;
            }
            const uint32_t an = a.size_, bn = b.size_;
            const uint8_t asign = a.sign_;
            if (asign == bsign) {
                const uint32_t big = an >= bn ? an : bn;
                if (big <= 2) {
                    // 64비트 덧셈 하나. 올림이 없으면 3 자리가 필요 없어 할당하지 않음.
                    const uint64_t x = a.low64(), y = b.low64();
                    const uint64_t sum = x + y;
                    if (sum >= x) {
                        uint32_t* rp = data(*out);   // 힙이 없으면 lo_ 두 칸, 있으면 용량 ≥ 3
                        rp[0] = uint32_t(sum);
                        rp[1] = uint32_t(sum >> 32);
                        out->size_ = 2;
                        out->sign_ = asign;
                        finish(*out);
                        return;
                    }
                }
                if (!reserve(*out, uint64_t(big) + 1)) {
                    YR_DEBUG_ALERT("BigInt: 할당 실패(+)");
                    setError(*out);
                    return;
                }
                const uint32_t* ap = data(a);
                const uint32_t* bp = data(b);
                uint32_t* rp = data(*out);
                const uint32_t c = an >= bn ? addN(rp, ap, an, bp, bn) : addN(rp, bp, bn, ap, an);
                rp[big] = c;
                out->size_ = big + 1;
                out->sign_ = asign;
            } else {
                const uint32_t big = an >= bn ? an : bn;
                if (!reserve(*out, big)) {
                    YR_DEBUG_ALERT("BigInt: 할당 실패(−)");
                    setError(*out);
                    return;
                }
                const uint32_t* ap = data(a);
                const uint32_t* bp = data(b);
                uint32_t* rp = data(*out);
                if (cmp(ap, an, bp, bn) >= 0) {
                    subN(rp, ap, an, bp, bn);
                    out->sign_ = asign;
                } else {
                    subN(rp, bp, bn, ap, an);
                    out->sign_ = bsign;
                }
                out->size_ = big;
            }
            finish(*out);
        }

        /// a <=> b 를 -1·0·1 로(둘 다 오류 아님). 0 은 늘 POS 라 부호가 다르면 부호로 정해짐.
        static int compare(const BigInt& a, const BigInt& b) {
            if (a.sign_ != b.sign_) { return a.sign_ == BigInt::POS ? 1 : -1; }
            const int c = cmp(data(a), a.size_, data(b), b.size_);
            return a.sign_ == BigInt::POS ? c : -c;
        }

        /// Karatsuba 문턱. 4 미만이면 재귀가 줄지 않아(n=3 → h+1=3) 4 로 올림.
        static uint32_t karatsubaLimbs() {
#if defined(YR_BIGINT_TEST_HOOKS)
            if (detail::bigintKaratsubaLimbs != 0) { return detail::bigintKaratsubaLimbs < 4 ? 4 : detail::bigintKaratsubaLimbs; }
#endif
            return BigInt::KARATSUBA_LIMBS;
        }

        /// out = a·b.
        static void mulSigned(BigInt* out, const BigInt& a, const BigInt& b) {
            if (a.sign_ == BigInt::ERR || b.sign_ == BigInt::ERR) {
                setError(*out);
                return;
            }
            const uint32_t an = a.size_, bn = b.size_;
            const uint8_t sign = uint8_t(a.sign_ ^ b.sign_);
            if (an == 0 || bn == 0) {
                out->size_ = 0;
                out->sign_ = BigInt::POS;
                finish(*out);
                return;
            }
            if (an <= 2 && bn <= 2) {
                // 64비트 안 두 수: 지역 4 칸에 학교식, 2 자리 안이면 할당 없이 씀. 별칭이 있어도 다 읽은 뒤 씀.
                uint32_t tmp[4];
                mulBasecase(tmp, data(a), an, data(b), bn);
                uint32_t n = an + bn;
                while (n != 0 && tmp[n - 1] == 0) { --n; }
                if (!reserve(*out, n)) {
                    YR_DEBUG_ALERT("BigInt: 할당 실패(×)");
                    setError(*out);
                    return;
                }
                std::memcpy(data(*out), tmp, size_t(n) * sizeof(uint32_t));
                out->size_ = n;
                out->sign_ = sign;
                finish(*out);
                return;
            }
            const uint64_t n = uint64_t(an) + bn;
            const uint32_t t = karatsubaLimbs();
            const uint32_t* ap = data(a);
            const uint32_t* bp = data(b);
            const bool aliased = out == &a || out == &b;
            uint32_t* fresh = nullptr;
            uint64_t freshCap = 0;
            uint32_t* rp = nullptr;
            if (aliased) {
                freshCap = n > out->cap_ ? n : out->cap_;
                fresh = n <= 0xFFFFFFFFull ? alloc(freshCap) : nullptr;
                rp = fresh;
            } else {
                out->size_ = 0;
                if (reserve(*out, n)) { rp = data(*out); }
            }
            const uint64_t wsn = an >= bn ? mulScratch(an, bn, t) : mulScratch(bn, an, t);
            uint32_t* ws = nullptr;
            if (rp != nullptr && wsn != 0) {
                ws = alloc(wsn);
                if (ws == nullptr) { rp = nullptr; }
            }
            if (rp == nullptr) {
                std::free(fresh);
                YR_DEBUG_ALERT("BigInt: 할당 실패(×)");
                setError(*out);
                return;
            }
            if (an >= bn) {
                mul(rp, ap, an, bp, bn, ws, t);
            } else {
                mul(rp, bp, bn, ap, an, ws, t);
            }
            std::free(ws);
            if (aliased) {
                std::free(out->heap_);
                out->heap_ = fresh;
                out->cap_ = uint32_t(freshCap);
            }
            out->size_ = uint32_t(n);
            out->sign_ = sign;
            finish(*out);
        }

        /// 크기 p[0..n) 를 x 에 씀(부호 sign). x 의 지금 값은 버림. 실패하면 false(x 는 그대로).
        static bool assign(BigInt& x, const uint32_t* p, uint32_t n, uint8_t sign) {
            x.size_ = 0;
            if (!reserve(x, n)) { return false; }
            if (n != 0) { std::memcpy(data(x), p, size_t(n) * sizeof(uint32_t)); }
            x.size_ = n;
            x.sign_ = sign;
            finish(x);
            return true;
        }

        /// q = a / b, r = a % b(C++ 규약). q·r 은 nullptr 이면 건너뜀, a·b 와 같아도 됨(q ≠ r).
        static void divSigned(BigInt* q, BigInt* r, const BigInt& a, const BigInt& b) {
            if (a.sign_ == BigInt::ERR || b.sign_ == BigInt::ERR) {
                if (q) { setError(*q); }
                if (r) { setError(*r); }
                return;
            }
            const uint32_t an = a.size_, bn = b.size_;
            if (bn == 0) {
                YR_DEBUG_ALERT("BigInt: 0 으로 나누기");
                if (q) { setError(*q); }
                if (r) { setError(*r); }
                return;
            }
            const uint8_t asign = a.sign_, bsign = b.sign_;
            const uint8_t qsign = uint8_t(asign ^ bsign);
            const uint32_t* ap = data(a);
            const uint32_t* bp = data(b);
            if (cmp(ap, an, bp, bn) < 0) {
                // |a| < |b|: 몫 0, 나머지 a. r 을 먼저(q 가 a 면 a 를 지우기 전에 복사).
                if (r && r != &a) { *r = a; }
                if (q) {
                    q->size_ = 0;
                    q->sign_ = BigInt::POS;
                    finish(*q);
                }
                return;
            }
            if (an <= 2) {
                // 64비트 안(|b| ≤ |a| 라 b 도): 64비트 나눗셈 하나, 할당 없음.
                const uint64_t x = a.low64(), y = b.low64();
                const uint64_t qv = x / y, rv = x % y;
                const uint32_t ql[2] = { uint32_t(qv), uint32_t(qv >> 32) };
                const uint32_t rl[2] = { uint32_t(rv), uint32_t(rv >> 32) };
                if (q) { assign(*q, ql, 2, qsign); }
                if (r) { assign(*r, rl, 2, asign); }
                return;
            }
            if (bn == 1) {
                // 한 자리 제수: 위에서부터 64/32 나눗셈.
                const uint64_t d = bp[0];
                uint64_t rem = 0;
                if (q) {
                    if (q != &a) {
                        q->size_ = 0;
                        if (!reserve(*q, an)) {
                            YR_DEBUG_ALERT("BigInt: 할당 실패(÷)");
                            setError(*q);
                            if (r) { setError(*r); }
                            return;
                        }
                        ap = data(a);
                    }
                    uint32_t* qp = data(*q);
                    for (uint32_t i = an; i-- > 0;) {
                        const uint64_t cur = (rem << 32) | ap[i];
                        qp[i] = uint32_t(cur / d);
                        rem = cur % d;
                    }
                    q->size_ = an;
                    q->sign_ = qsign;
                    finish(*q);
                } else {
                    for (uint32_t i = an; i-- > 0;) {
                        rem = ((rem << 32) | ap[i]) % d;
                    }
                }
                if (r) {
                    const uint32_t rv = uint32_t(rem);
                    assign(*r, &rv, rem != 0 ? 1 : 0, asign);   // 1 자리는 할당이 없음
                }
                return;
            }
            // Knuth 알고리즘 D. 임시: un(an+1) · vn(bn) · qd(an−bn+1) 한 번에.
            const uint32_t qn = an - bn + 1;
            uint32_t* ws = alloc(uint64_t(an) + 1 + bn + qn);
            if (ws == nullptr) {
                YR_DEBUG_ALERT("BigInt: 할당 실패(÷)");
                if (q) { setError(*q); }
                if (r) { setError(*r); }
                return;
            }
            uint32_t* un = ws;
            uint32_t* vn = ws + an + 1;
            uint32_t* qd = vn + bn;
            // 정규화: 제수 맨 위 비트가 1 이 되게 왼쪽으로 s 비트.
            uint32_t s = 0;
            {
                uint32_t top = bp[bn - 1];
                while ((top & 0x80000000u) == 0) { top <<= 1; ++s; }
            }
            if (s == 0) {
                std::memcpy(vn, bp, size_t(bn) * sizeof(uint32_t));
                std::memcpy(un, ap, size_t(an) * sizeof(uint32_t));
                un[an] = 0;
            } else {
                for (uint32_t i = bn - 1; i > 0; --i) { vn[i] = (bp[i] << s) | (bp[i - 1] >> (32 - s)); }
                vn[0] = bp[0] << s;
                un[an] = ap[an - 1] >> (32 - s);
                for (uint32_t i = an - 1; i > 0; --i) { un[i] = (ap[i] << s) | (ap[i - 1] >> (32 - s)); }
                un[0] = ap[0] << s;
            }
            const uint64_t vTop = vn[bn - 1];
            const uint64_t vNext = vn[bn - 2];
            for (uint32_t j = qn; j-- > 0;) {
                // 몫 추정: 위 두 자리 / 제수 맨 위 자리, 다음 자리로 많아야 두 번 보정.
                const uint64_t num = (uint64_t(un[j + bn]) << 32) | un[j + bn - 1];
                uint64_t qhat = num / vTop;
                uint64_t rhat = num - qhat * vTop;
                while (qhat > 0xFFFFFFFFull || qhat * vNext > ((rhat << 32) | un[j + bn - 2])) {
                    --qhat;
                    rhat += vTop;
#if defined(YR_BIGINT_TEST_HOOKS)
                    ++detail::bigintKnuthAdjust;
#endif
                    if (rhat > 0xFFFFFFFFull) { break; }
                }
                // un[j..j+bn] −= qhat·vn
                int64_t k = 0;
                int64_t tt = 0;
                for (uint32_t i = 0; i < bn; ++i) {
                    const uint64_t p = qhat * vn[i];
                    tt = int64_t(un[i + j]) - k - int64_t(p & 0xFFFFFFFFull);
                    un[i + j] = uint32_t(tt);
                    k = int64_t(p >> 32) - (tt >> 32);
                }
                tt = int64_t(un[j + bn]) - k;
                un[j + bn] = uint32_t(tt);
                if (tt < 0) {
                    // 추정이 하나 컸음: 한 번 되더함.
                    --qhat;
#if defined(YR_BIGINT_TEST_HOOKS)
                    ++detail::bigintKnuthAddBack;
#endif
                    uint64_t c = 0;
                    for (uint32_t i = 0; i < bn; ++i) {
                        c += uint64_t(un[i + j]) + vn[i];
                        un[i + j] = uint32_t(c);
                        c >>= 32;
                    }
                    un[j + bn] += uint32_t(c);
                }
                qd[j] = uint32_t(qhat);
            }
            // 나머지 = un[0..bn) >> s
            if (s != 0) {
                for (uint32_t i = 0; i < bn - 1; ++i) { un[i] = (un[i] >> s) | (un[i + 1] << (32 - s)); }
                un[bn - 1] >>= s;
            }
            bool ok = true;
            if (q) { ok = assign(*q, qd, qn, qsign); }
            if (ok && r) { ok = assign(*r, un, bn, asign); }
            std::free(ws);
            if (!ok) {
                YR_DEBUG_ALERT("BigInt: 할당 실패(÷)");
                if (q) { setError(*q); }
                if (r) { setError(*r); }
            }
        }
    };

    // ---------------------------------------------------------------- 만들기·복사·이동
    BigInt::BigInt(int64_t v) : heap_(nullptr), size_(0), cap_(0), sign_(v < 0 ? NEG : POS) {
        const uint64_t m = v < 0 ? 0 - uint64_t(v) : uint64_t(v);
        lo_[0] = uint32_t(m);
        lo_[1] = uint32_t(m >> 32);
        size_ = lo_[1] != 0 ? 2 : (lo_[0] != 0 ? 1 : 0);
    }

    BigInt::BigInt(uint64_t v) : heap_(nullptr), size_(0), cap_(0), sign_(POS) {
        lo_[0] = uint32_t(v);
        lo_[1] = uint32_t(v >> 32);
        size_ = lo_[1] != 0 ? 2 : (lo_[0] != 0 ? 1 : 0);
    }

    BigInt::~BigInt() { std::free(heap_); }

    BigInt::BigInt(const BigInt& o) : heap_(nullptr), size_(o.size_), cap_(0), sign_(o.sign_) {
        lo_[0] = o.lo_[0];
        lo_[1] = o.lo_[1];
        if (o.size_ > 2) {
            heap_ = BigIntKernel::alloc(o.size_);
            if (heap_ == nullptr) {
                YR_DEBUG_ALERT("BigInt: 할당 실패(복사)");
                BigIntKernel::setError(*this);
                return;
            }
            cap_ = o.size_;
            std::memcpy(heap_, o.heap_, size_t(o.size_) * sizeof(uint32_t));
        }
    }

    BigInt::BigInt(BigInt&& o) noexcept : heap_(o.heap_), size_(o.size_), cap_(o.cap_), sign_(o.sign_) {
        lo_[0] = o.lo_[0];
        lo_[1] = o.lo_[1];
        o.heap_ = nullptr;
        o.size_ = 0;
        o.cap_ = 0;
        o.sign_ = POS;
        o.lo_[0] = 0;
        o.lo_[1] = 0;
    }

    BigInt& BigInt::operator=(const BigInt& o) {
        if (this == &o) { return *this; }
        if (o.sign_ == ERR) {
            BigIntKernel::setError(*this);
            return *this;
        }
        if (!BigIntKernel::assign(*this, BigIntKernel::data(o), o.size_, o.sign_)) {
            YR_DEBUG_ALERT("BigInt: 할당 실패(복사)");
            BigIntKernel::setError(*this);
        }
        return *this;
    }

    BigInt& BigInt::operator=(BigInt&& o) noexcept {
        if (this == &o) { return *this; }
        std::free(heap_);
        heap_ = o.heap_;
        size_ = o.size_;
        cap_ = o.cap_;
        sign_ = o.sign_;
        lo_[0] = o.lo_[0];
        lo_[1] = o.lo_[1];
        o.heap_ = nullptr;
        o.size_ = 0;
        o.cap_ = 0;
        o.sign_ = POS;
        o.lo_[0] = 0;
        o.lo_[1] = 0;
        return *this;
    }

    BigInt BigInt::fromDecimal(std::string_view s) {
        BigInt x;
        const bool neg = !s.empty() && s[0] == '-';
        const size_t start = neg ? 1 : 0;
        const size_t nd = s.size() - start;
        bool bad = nd == 0;
        for (size_t i = start; i < s.size() && !bad; ++i) { bad = s[i] < '0' || s[i] > '9'; }
        if (bad) {
            YR_DEBUG_ALERT("BigInt::fromDecimal: 잘못된 10진 문자열");
            BigIntKernel::setError(x);
            return x;
        }
        // 자리 수 상한: ⌈유효 숫자·log2(10)/32⌉(3402/32768 ≥ log2(10)/32). 3 자리 이하로 들 수 있으면 미리 잡지 않고
        // 필요할 때 늘림(64비트 안 값은 할당 없음).
        size_t sig = nd;
        for (size_t i = start; i < s.size() && s[i] == '0'; ++i) { --sig; }
        const uint64_t bound = (uint64_t(sig) * 3402 + 32767) / 32768;
        if (bound > 3 && !BigIntKernel::reserve(x, bound)) {
            YR_DEBUG_ALERT("BigInt: 할당 실패(fromDecimal)");
            BigIntKernel::setError(x);
            return x;
        }
        uint32_t* p = BigIntKernel::data(x);
        uint32_t n = 0;
        // 앞 조각은 nd % 9 자리(0 이면 9), 그 뒤는 9 자리씩: x = x·10^len + 조각.
        size_t i = start;
        size_t len = nd % 9 == 0 ? 9 : nd % 9;
        while (i < s.size()) {
            uint32_t chunk = 0;
            uint32_t scale = 1;
            for (size_t k = 0; k < len; ++k) {
                chunk = chunk * 10 + uint32_t(s[i + k] - '0');
                scale *= 10;
            }
            i += len;
            len = 9;
            uint64_t c = chunk;
            for (uint32_t j = 0; j < n; ++j) {
                c += uint64_t(p[j]) * scale;
                p[j] = uint32_t(c);
                c >>= 32;
            }
            if (c != 0) {
                if (n == (x.heap_ != nullptr ? x.cap_ : 2u)) {
                    x.size_ = n;
                    if (!BigIntKernel::reserve(x, uint64_t(n) + 1)) {
                        YR_DEBUG_ALERT("BigInt: 할당 실패(fromDecimal)");
                        BigIntKernel::setError(x);
                        return x;
                    }
                    p = BigIntKernel::data(x);
                }
                p[n++] = uint32_t(c);
            }
        }
        x.size_ = n;
        x.sign_ = neg ? NEG : POS;
        BigIntKernel::finish(x);
        return x;
    }

    // ---------------------------------------------------------------- 꺼내기
    bool BigInt::fitsInt64() const {
        if (sign_ == ERR || size_ > 2) { return false; }
        const uint64_t m = low64();
        return sign_ == NEG ? m <= (uint64_t(1) << 63) : m < (uint64_t(1) << 63);
    }

    int64_t BigInt::toInt64() const {
        const uint64_t m = low64();
        return int64_t(sign_ == NEG ? 0 - m : m);
    }

    double BigInt::toDouble() const {
        if (sign_ == ERR) { return std::numeric_limits<double>::quiet_NaN(); }
        if (size_ == 0) { return 0.0; }
        const uint32_t* p = BigIntKernel::data(*this);
        // 맨 위 63비트를 떼고(맨 위 비트가 62 번), 버린 비트가 하나라도 있으면 맨 아래 비트에 붙여(sticky)
        // int64 → double 변환이 짝수 쪽 반올림을 바로 하게 합니다. 변환 전 63비트 안이라 부호 있는 변환 하나.
        uint32_t lead = 0;
        {
            uint32_t top = p[size_ - 1];
            while ((top & 0x80000000u) == 0) { top <<= 1; ++lead; }
        }
        const uint64_t bits = uint64_t(size_) * 32 - lead;   // 비트 길이
        uint64_t m = 0;
        int64_t exp = 0;
        if (bits <= 63) {
            m = low64();
        } else {
            // 위 63비트를 [bits−63, bits) 에서 떼어 옴.
            const uint64_t lowBit = bits - 63;
            const uint32_t w = uint32_t(lowBit / 32);
            const uint32_t sh = uint32_t(lowBit % 32);
            // 자리 w..w+2 (최대 96비트)를 모아 sh 만큼 오른쪽.
            const uint64_t lo64 = uint64_t(p[w]) | (w + 1 < size_ ? uint64_t(p[w + 1]) << 32 : 0);
            const uint64_t hi32 = w + 2 < size_ ? p[w + 2] : 0;
            m = sh == 0 ? lo64 : (lo64 >> sh) | (hi32 << (64 - sh));
            m &= 0x7FFFFFFFFFFFFFFFull;
            bool sticky = sh != 0 && (p[w] & ((uint32_t(1) << sh) - 1)) != 0;
            for (uint32_t i = 0; i < w && !sticky; ++i) { sticky = p[i] != 0; }
            m |= sticky ? 1 : 0;
            exp = int64_t(lowBit);
        }
        const double mag = std::ldexp(double(int64_t(m)), int(exp > 2000 ? 2000 : exp));
        return sign_ == NEG ? -mag : mag;
    }

    std::string BigInt::toDecimal() const {
        if (sign_ == ERR) { return "nan"; }
        if (size_ == 0) { return "0"; }
        if (size_ <= 2) {
            // 64비트 안: 임시 자리 없이 바로.
            char buf[21];
            int k = 0;
            uint64_t v = low64();
            do { buf[k++] = char('0' + v % 10); v /= 10; } while (v != 0);
            std::string out;
            out.reserve(size_t(k) + 1);
            if (sign_ == NEG) { out.push_back('-'); }
            while (k > 0) { out.push_back(buf[--k]); }
            return out;
        }
        // 10^9 로 위에서부터 나눠 조각을 아래 자리부터 모음. 조각 수 상한: 자리·32·log10(2)/9 + 1.
        const uint32_t n0 = size_;
        const uint64_t maxChunks = uint64_t(n0) * 32 * 30103 / 900000 + 2;
        uint32_t* ws = BigIntKernel::alloc(uint64_t(n0) + maxChunks);
        if (ws == nullptr) {
            YR_DEBUG_ALERT("BigInt: 할당 실패(toDecimal)");
            return "nan";
        }
        uint32_t* t = ws;
        uint32_t* chunks = ws + n0;
        std::memcpy(t, BigIntKernel::data(*this), size_t(n0) * sizeof(uint32_t));
        uint32_t n = n0;
        uint64_t nc = 0;
        while (n != 0) {
            uint64_t rem = 0;
            for (uint32_t i = n; i-- > 0;) {
                const uint64_t cur = (rem << 32) | t[i];
                t[i] = uint32_t(cur / 1000000000u);
                rem = cur % 1000000000u;
            }
            chunks[nc++] = uint32_t(rem);
            while (n != 0 && t[n - 1] == 0) { --n; }
        }
        std::string out;
        out.resize(size_t(nc) * 9 + 1);
        char* o = out.data();
        if (sign_ == NEG) { *o++ = '-'; }
        {
            // 맨 위 조각은 앞 0 없이.
            char buf[10];
            int k = 0;
            uint32_t v = chunks[nc - 1];
            do { buf[k++] = char('0' + v % 10); v /= 10; } while (v != 0);
            while (k > 0) { *o++ = buf[--k]; }
        }
        for (uint64_t c = nc - 1; c-- > 0;) {
            uint32_t v = chunks[c];
            for (int k = 8; k >= 0; --k) {
                o[k] = char('0' + v % 10);
                v /= 10;
            }
            o += 9;
        }
        out.resize(size_t(o - out.data()));
        std::free(ws);
        return out;
    }

    // ---------------------------------------------------------------- 산술
    BigInt BigInt::operator-() const {
        BigInt r(*this);
        if (r.sign_ != ERR && r.size_ != 0) { r.sign_ = r.sign_ == NEG ? POS : NEG; }
        return r;
    }

    BigInt abs(const BigInt& a) {
        BigInt r(a);
        if (r.sign_ == BigInt::NEG) { r.sign_ = BigInt::POS; }
        return r;
    }

    BigInt& BigInt::operator+=(const BigInt& b) {
        BigIntKernel::addSigned(this, *this, b, b.sign_);
        return *this;
    }

    BigInt& BigInt::operator-=(const BigInt& b) {
        BigIntKernel::addSigned(this, *this, b, b.sign_ == NEG ? POS : NEG);
        return *this;
    }

    BigInt& BigInt::operator*=(const BigInt& b) {
        BigIntKernel::mulSigned(this, *this, b);
        return *this;
    }

    BigInt& BigInt::operator/=(const BigInt& b) {
        BigIntKernel::divSigned(this, nullptr, *this, b);
        return *this;
    }

    BigInt& BigInt::operator%=(const BigInt& b) {
        BigIntKernel::divSigned(nullptr, this, *this, b);
        return *this;
    }

    BigInt operator+(const BigInt& a, const BigInt& b) {
        BigInt r;
        BigIntKernel::addSigned(&r, a, b, b.sign_);
        return r;
    }

    BigInt operator-(const BigInt& a, const BigInt& b) {
        BigInt r;
        BigIntKernel::addSigned(&r, a, b, b.sign_ == BigInt::NEG ? BigInt::POS : BigInt::NEG);
        return r;
    }

    BigInt operator*(const BigInt& a, const BigInt& b) {
        BigInt r;
        BigIntKernel::mulSigned(&r, a, b);
        return r;
    }

    BigInt operator/(const BigInt& a, const BigInt& b) {
        BigInt r;
        BigIntKernel::divSigned(&r, nullptr, a, b);
        return r;
    }

    BigInt operator%(const BigInt& a, const BigInt& b) {
        BigInt r;
        BigIntKernel::divSigned(nullptr, &r, a, b);
        return r;
    }

    BigIntDivMod divmod(const BigInt& a, const BigInt& b) {
        BigIntDivMod qr;
        BigIntKernel::divSigned(&qr.quot, &qr.rem, a, b);
        return qr;
    }

    BigInt pow(const BigInt& base, uint64_t exp) {
        BigInt result(int64_t(1));
        if (base.sign_ == BigInt::ERR) {
            BigIntKernel::setError(result);
            return result;
        }
        BigInt b(base);
        while (exp != 0) {
            if (exp & 1) { BigIntKernel::mulSigned(&result, result, b); }
            exp >>= 1;
            if (exp != 0) { BigIntKernel::mulSigned(&b, b, b); }
            if (result.sign_ == BigInt::ERR || b.sign_ == BigInt::ERR) {
                BigIntKernel::setError(result);
                return result;
            }
        }
        return result;
    }

    // ---------------------------------------------------------------- 비교(오류가 끼면 모두 false)
    bool operator==(const BigInt& a, const BigInt& b) {
        if (a.sign_ == BigInt::ERR || b.sign_ == BigInt::ERR) { return false; }
        return BigIntKernel::compare(a, b) == 0;
    }
    bool operator!=(const BigInt& a, const BigInt& b) {
        if (a.sign_ == BigInt::ERR || b.sign_ == BigInt::ERR) { return false; }
        return BigIntKernel::compare(a, b) != 0;
    }
    bool operator<(const BigInt& a, const BigInt& b) {
        if (a.sign_ == BigInt::ERR || b.sign_ == BigInt::ERR) { return false; }
        return BigIntKernel::compare(a, b) < 0;
    }
    bool operator<=(const BigInt& a, const BigInt& b) {
        if (a.sign_ == BigInt::ERR || b.sign_ == BigInt::ERR) { return false; }
        return BigIntKernel::compare(a, b) <= 0;
    }
    bool operator>(const BigInt& a, const BigInt& b) {
        if (a.sign_ == BigInt::ERR || b.sign_ == BigInt::ERR) { return false; }
        return BigIntKernel::compare(a, b) > 0;
    }
    bool operator>=(const BigInt& a, const BigInt& b) {
        if (a.sign_ == BigInt::ERR || b.sign_ == BigInt::ERR) { return false; }
        return BigIntKernel::compare(a, b) >= 0;
    }

} // namespace yr
