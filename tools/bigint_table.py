#!/usr/bin/env python3
"""BigInt(spec-16 G) 고정 대조표 생성·파이썬 int 측정.

  python tools/bigint_table.py            tests/unit/bigint/bigint_table.inc 를 다시 씀(시드 고정, 같은 내용)
  python tools/bigint_table.py bench      파이썬 int 의 곱·divmod·10진 변환 자리 수별 시간(ns/연산, 대략 기준)

나눗셈은 C++ 규약(0 쪽 버림, 나머지 부호 = 나뉘는 수)으로 바꿔 적습니다.
"""
import os
import random
import sys
import time

sys.set_int_max_str_digits(0)

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, '..', 'tests', 'unit', 'bigint', 'bigint_table.inc')


def cdivmod(a, b):
    q = abs(a) // abs(b)
    if (a < 0) != (b < 0):
        q = -q
    return q, a - q * b


def rand_bits(rng, bits):
    if bits == 0:
        return 0
    v = rng.getrandbits(bits)
    return v | (1 << (bits - 1))


def signed(rng, v):
    return -v if rng.random() < 0.5 else v


def main():
    rng = random.Random(20261109)
    mul = []      # (a, b, a*b)
    div = []      # (a, b, q, r)
    pw = []       # (base, exp, base**exp)
    dec = []      # 10진 문자열(왕복·값 비교: 아래 자리 2^k 로 만든 값)
    # 곱: 작은 것부터 Karatsuba 문턱 앞뒤(32비트 자리 20~120), 한쪽만 큰 것, 수천 자리.
    for abits, bbits in [(1, 1), (32, 32), (33, 31), (64, 64), (65, 64), (96, 128), (640, 640), (1280, 1300),
                         (1280, 64), (2560, 2600), (3840, 3840), (3200, 1600), (6400, 6400), (9000, 300), (16000, 15000)]:
        for _ in range(2):
            a = signed(rng, rand_bits(rng, abits))
            b = signed(rng, rand_bits(rng, bbits))
            mul.append((a, b, a * b))
    # 모든 자리가 0xFFFFFFFF 인 수끼리(올림이 끝까지 번짐)
    for k in [1, 2, 3, 40, 41, 80]:
        m = (1 << (32 * k)) - 1
        mul.append((m, m, m * m))
    # divmod: 한 자리 제수, 같은 길이, 긴 피제수, 부호 넷
    for abits, bbits in [(64, 32), (200, 31), (200, 32), (1000, 33), (1000, 64), (1000, 990), (3000, 1500), (9000, 100),
                         (9000, 8990), (500, 500), (128, 96)]:
        for sa in (1, -1):
            for sb in (1, -1):
                a = sa * rand_bits(rng, abits)
                b = sb * rand_bits(rng, bbits)
                div.append((a, b) + cdivmod(a, b))
    # Knuth D 보정: 제수 위 자리 0x80000000·다음 자리 큰 값, 피제수 위 자리가 제수 위 자리와 같음
    for k in [2, 3, 5]:
        b = (0x80000000 << (32 * (k - 1))) | ((1 << (32 * (k - 1))) - 1)
        a = (b << 64) - 1
        div.append((a, b) + cdivmod(a, b))
        a = b * ((1 << 64) - 1) + (b - 1)
        div.append((a, b) + cdivmod(a, b))
    # 보정 루프(qhat 를 줄임)·되더하기(qhat 가 하나 큼)가 실제로 도는 값(32비트 자리, 하위 자리가 앞). 시험이 횟수도 셈.
    def from_limbs(l):
        return sum(x << (32 * i) for i, x in enumerate(l))
    for ul, vl in [([0, 0xFFFFFFFE, 0x80000000], [0xFFFFFFFF, 0x80000000]),        # 보정 3번
                   ([0, 0, 0x80000000, 0x7FFFFFFF], [1, 0, 0x80000000]),           # 되더하기
                   ([3, 0, 0x80000000], [1, 0, 0x20000000])]:                      # 되더하기(정규화 시프트 2)
        a = from_limbs(ul)
        b = from_limbs(vl)
        for sa in (1, -1):
            div.append((sa * a, b) + cdivmod(sa * a, b))
    # 거듭제곱
    for base, e in [(0, 0), (0, 5), (1, 1000), (-1, 999), (2, 100), (-3, 211), (10, 50), (7, 1000), (-123456789, 37), (2**64 - 1, 9), (3, 4000)]:
        pw.append((base, e, base ** e))
    # 10진: 10^k 앞뒤, 무작위
    for k in [1, 9, 10, 18, 19, 20, 38, 100, 1000]:
        for v in (10 ** k - 1, 10 ** k, 10 ** k + 1):
            dec.append(v)
            dec.append(-v)
    for bits in [31, 63, 64, 65, 300, 3000, 10000]:
        dec.append(signed(rng, rand_bits(rng, bits)))

    lines = ['// tools/bigint_table.py 가 만든 고정 대조표(파이썬 int). 손으로 고치지 않습니다.', '']
    lines.append('static const char* const MUL_TABLE[][3] = {')
    for a, b, p in mul:
        lines.append('    { "%d", "%d", "%d" },' % (a, b, p))
    lines.append('};')
    lines.append('static const char* const DIV_TABLE[][4] = {')
    for a, b, q, r in div:
        lines.append('    { "%d", "%d", "%d", "%d" },' % (a, b, q, r))
    lines.append('};')
    lines.append('struct PowCase { const char* base; uint64_t exp; const char* result; };')
    lines.append('static const PowCase POW_TABLE[] = {')
    for b, e, r in pw:
        lines.append('    { "%d", %dull, "%d" },' % (b, e, r))
    lines.append('};')
    lines.append('/// 10진 문자열과 그 값의 하위 64비트(크기)·부호.')
    lines.append('struct DecCase { const char* text; uint64_t low64; bool neg; };')
    lines.append('static const DecCase DEC_TABLE[] = {')
    for v in dec:
        lines.append('    { "%d", 0x%016Xull, %s },' % (v, abs(v) & ((1 << 64) - 1), 'true' if v < 0 else 'false'))
    lines.append('};')
    with open(OUT, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(lines) + '\n')
    print('wrote %s (%d mul, %d div, %d pow, %d dec)' % (os.path.normpath(OUT), len(mul), len(div), len(pw), len(dec)))


def bench():
    rng = random.Random(1)
    print('python int: ns/연산 (자리 = 32비트)')
    for limbs in [2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096]:
        a = rand_bits(rng, 32 * limbs)
        b = rand_bits(rng, 32 * limbs)
        n2 = rand_bits(rng, 64 * limbs)
        reps = max(3, 200000 // (limbs * limbs))
        t0 = time.perf_counter()
        for _ in range(reps):
            a * b
        tm = (time.perf_counter() - t0) / reps * 1e9
        t0 = time.perf_counter()
        for _ in range(reps):
            divmod(n2, b)
        td = (time.perf_counter() - t0) / reps * 1e9
        dreps = max(1, reps // 4)
        t0 = time.perf_counter()
        for _ in range(dreps):
            s = str(a)
        ts = (time.perf_counter() - t0) / dreps * 1e9
        t0 = time.perf_counter()
        for _ in range(dreps):
            int(s)
        tp = (time.perf_counter() - t0) / dreps * 1e9
        print('  %5d 자리 | 곱 %12.0f | divmod(2n/n) %12.0f | 10진 쓰기 %12.0f | 읽기 %12.0f' % (limbs, tm, td, ts, tp))


if __name__ == '__main__':
    if len(sys.argv) > 1 and sys.argv[1] == 'bench':
        bench()
    else:
        main()
