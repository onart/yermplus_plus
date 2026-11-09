// BitFlags(spec-14 F) 단위 시험.
// 대부분은 static_assert(컴파일되면 통과)이고, 막는 변환·연산은 SFINAE 검출로 "안 됨"을 확인합니다.
// 같은 값을 실행 중에도 한 번 더 셈해(최적화가 접지 못하게 volatile 로 들임) 실행 시험으로 봅니다.

#include "yr_bitflags.h"   // build.bat 이 /I 로 src/core(돌연변이면 사본)를 줌

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <type_traits>
#include <utility>

namespace yr {
    enum class TStage : uint8_t { A = 1, B = 2, C = 4, BC = 6, D = 0x80 };   // BC: 여러 비트 값(has 는 모두 켜졌는지)
    enum class TOther : uint8_t { X = 1, Y = 2 };
    enum class TWide : uint64_t { LO = 1, HI = 1ull << 63 };
    enum class TSigned { P = 1, Q = 1 << 30 };     // 바탕 int(기본)
    enum TPlain { PLAIN_1 = 1, PLAIN_2 = 2 };      // 범위 없는 열거형: 대상 아님
    namespace ui { enum class TKey : uint16_t { SHIFT = 1, CTRL = 2, ALT = 0x100 }; }
    namespace tnest { enum class TNest { M = 1, N = 2 }; }   // using 을 두지 않은 중첩 이름공간
}

// ---- 검출: 모두 전역(yr 바깥)에서 셈하므로 ADL 로 잡히는지까지 봅니다.
template<class A, class B, class = void> struct CanOr : std::false_type {};
template<class A, class B> struct CanOr<A, B, std::void_t<decltype(std::declval<A>() | std::declval<B>())>> : std::true_type {};
template<class A, class B, class = void> struct CanAnd : std::false_type {};
template<class A, class B> struct CanAnd<A, B, std::void_t<decltype(std::declval<A>() & std::declval<B>())>> : std::true_type {};
template<class A, class B, class = void> struct CanXor : std::false_type {};
template<class A, class B> struct CanXor<A, B, std::void_t<decltype(std::declval<A>() ^ std::declval<B>())>> : std::true_type {};
template<class A, class = void> struct CanNot : std::false_type {};
template<class A> struct CanNot<A, std::void_t<decltype(~std::declval<A>())>> : std::true_type {};
template<class A, class = void> struct CanLNot : std::false_type {};
template<class A> struct CanLNot<A, std::void_t<decltype(!std::declval<A>())>> : std::true_type {};
template<class A, class B, class = void> struct CanOrEq : std::false_type {};
template<class A, class B> struct CanOrEq<A, B, std::void_t<decltype(std::declval<A&>() |= std::declval<B>())>> : std::true_type {};
template<class A, class B, class = void> struct CanAndEq : std::false_type {};
template<class A, class B> struct CanAndEq<A, B, std::void_t<decltype(std::declval<A&>() &= std::declval<B>())>> : std::true_type {};
template<class A, class B, class = void> struct CanXorEq : std::false_type {};
template<class A, class B> struct CanXorEq<A, B, std::void_t<decltype(std::declval<A&>() ^= std::declval<B>())>> : std::true_type {};
template<class A, class B, class = void> struct CanEq : std::false_type {};
template<class A, class B> struct CanEq<A, B, std::void_t<decltype(std::declval<A>() == std::declval<B>())>> : std::true_type {};
template<class A, class B, class = void> struct CanNe : std::false_type {};
template<class A, class B> struct CanNe<A, B, std::void_t<decltype(std::declval<A>() != std::declval<B>())>> : std::true_type {};
template<class A, class B, class = void> struct CanHas : std::false_type {};
template<class A, class B> struct CanHas<A, B, std::void_t<decltype(std::declval<A>().has(std::declval<B>()))>> : std::true_type {};
template<class A, class B, class = void> struct CanClear : std::false_type {};
template<class A, class B> struct CanClear<A, B, std::void_t<decltype(std::declval<A&>().clear(std::declval<B>()))>> : std::true_type {};

using yr::BitFlags;
using S = yr::TStage;
using O = yr::TOther;
using FS = BitFlags<S>;
using FO = BitFlags<O>;
using K = yr::ui::TKey;
using FK = BitFlags<K>;

// ---- 막는 변환(§1)
static_assert(!std::is_convertible_v<int, FS>, "정수 -> BitFlags 암묵");
static_assert(!std::is_convertible_v<uint8_t, FS>, "바탕 정수 -> BitFlags 암묵");
static_assert(!std::is_constructible_v<FS, int>, "정수 -> BitFlags 명시도 없음");
static_assert(!std::is_constructible_v<FS, uint8_t>, "바탕 정수 -> BitFlags 명시도 없음");
static_assert(!std::is_convertible_v<FS, FO> && !std::is_constructible_v<FO, FS>, "BitFlags<E1> -> BitFlags<E2>");
static_assert(!std::is_convertible_v<FO, FS> && !std::is_constructible_v<FS, FO>, "BitFlags<E2> -> BitFlags<E1>");
static_assert(!std::is_convertible_v<O, FS> && !std::is_constructible_v<FS, O>, "E2 -> BitFlags<E1>");
static_assert(!std::is_convertible_v<FS, bool> && !std::is_constructible_v<bool, FS>, "BitFlags -> bool(맥락 변환도)");
static_assert(!std::is_convertible_v<FS, int> && !std::is_constructible_v<int, FS>, "BitFlags -> 정수");
static_assert(!std::is_convertible_v<FS, uint8_t> && !std::is_constructible_v<uint8_t, FS>, "BitFlags -> 바탕 정수");
static_assert(!std::is_convertible_v<FS, S> && !std::is_constructible_v<S, FS>, "BitFlags -> E");
static_assert(!CanLNot<FS>::value, "!f 없음 — !f.any() 로");
static_assert(!std::is_assignable_v<FS&, int> && !std::is_assignable_v<FS&, FO> && !std::is_assignable_v<FS&, O>, "섞인 대입");

// ---- 여는 변환
static_assert(std::is_convertible_v<S, FS>, "E -> BitFlags<E> 암묵");
static_assert(std::is_nothrow_default_constructible_v<FS> && std::is_trivially_copyable_v<FS>, "껍데기");
static_assert(sizeof(FS) == sizeof(uint8_t) && sizeof(BitFlags<yr::TWide>) == 8, "바탕 정수 하나");
static_assert(std::is_same_v<FS::Bits, uint8_t> && std::is_same_v<BitFlags<yr::TSigned>::Bits, int>, "바탕은 underlying_type_t");
static_assert(std::is_same_v<decltype(std::declval<FS>().bits()), uint8_t>, "bits() 꼴");

// ---- 되는 연산과 결과 꼴
template<class E>
struct OpenOps {
    using F = BitFlags<E>;
    static constexpr bool value =
        CanOr<E, E>::value && CanOr<F, E>::value && CanOr<E, F>::value && CanOr<F, F>::value &&
        CanAnd<E, E>::value && CanAnd<F, E>::value && CanAnd<E, F>::value && CanAnd<F, F>::value &&
        CanXor<E, E>::value && CanXor<F, E>::value && CanXor<E, F>::value && CanXor<F, F>::value &&
        CanNot<E>::value && CanNot<F>::value &&
        CanOrEq<F, E>::value && CanOrEq<F, F>::value && CanAndEq<F, E>::value && CanAndEq<F, F>::value &&
        CanXorEq<F, E>::value && CanXorEq<F, F>::value &&
        CanEq<F, F>::value && CanEq<F, E>::value && CanEq<E, F>::value && CanNe<F, F>::value && CanNe<F, E>::value &&
        CanHas<F, E>::value && CanClear<F, E>::value &&
        std::is_same_v<decltype(std::declval<E>() | std::declval<E>()), F> &&
        std::is_same_v<decltype(std::declval<E>() & std::declval<E>()), F> &&
        std::is_same_v<decltype(std::declval<E>() ^ std::declval<E>()), F> &&
        std::is_same_v<decltype(~std::declval<E>()), F> &&
        std::is_same_v<decltype(std::declval<F>() | std::declval<E>()), F> &&
        std::is_same_v<decltype(std::declval<E>() & std::declval<F>()), F> &&
        std::is_same_v<decltype(std::declval<F>() ^ std::declval<F>()), F> &&
        std::is_same_v<decltype(~std::declval<F>()), F> &&
        std::is_same_v<decltype(std::declval<F&>() |= std::declval<E>()), F&>;
};
static_assert(OpenOps<S>::value, "yr 열거형: 연산이 yr 바깥에서 잡힘");
static_assert(OpenOps<yr::TWide>::value && OpenOps<yr::TSigned>::value, "다른 바탕 정수");
static_assert(OpenOps<K>::value, "yr::ui 열거형: using 선언으로 yr 바깥에서 잡힘(§3-1)");

// ---- 막는 연산(섞기)
template<class E1, class E2>
struct ClosedMix {
    using F1 = BitFlags<E1>;
    using F2 = BitFlags<E2>;
    static constexpr bool value =
        !CanOr<E1, E2>::value && !CanOr<F1, E2>::value && !CanOr<E2, F1>::value && !CanOr<F1, F2>::value &&
        !CanAnd<E1, E2>::value && !CanAnd<F1, E2>::value && !CanAnd<F1, F2>::value &&
        !CanXor<E1, E2>::value && !CanXor<F1, E2>::value && !CanXor<F1, F2>::value &&
        !CanOrEq<F1, E2>::value && !CanOrEq<F1, F2>::value && !CanAndEq<F1, F2>::value && !CanXorEq<F1, E2>::value &&
        !CanEq<F1, F2>::value && !CanEq<F1, E2>::value && !CanNe<F1, F2>::value &&
        !CanHas<F1, E2>::value && !CanClear<F1, E2>::value;
};
static_assert(ClosedMix<S, O>::value && ClosedMix<O, S>::value && ClosedMix<S, K>::value, "다른 열거형끼리");
static_assert(!CanOr<FS, int>::value && !CanOr<int, FS>::value && !CanOr<S, int>::value && !CanOr<FS, uint8_t>::value, "정수와 |");
static_assert(!CanAnd<FS, int>::value && !CanXor<int, S>::value, "정수와 &·^");
static_assert(!CanOrEq<FS, int>::value && !CanAndEq<FS, uint8_t>::value && !CanXorEq<FS, int>::value, "정수와 op=");
static_assert(!CanEq<FS, int>::value && !CanEq<int, FS>::value && !CanNe<FS, uint8_t>::value, "정수와 ==");
static_assert(!CanHas<FS, int>::value && !CanClear<FS, int>::value, "정수로 has·clear");
static_assert(!CanOrEq<S, S>::value, "E 자체에 |= 는 없음(BitFlags 에 담아서)");

// ---- 대상 밖은 그대로
static_assert(std::is_same_v<decltype(yr::PLAIN_1 | yr::PLAIN_2), int>, "범위 없는 열거형은 내장 | 그대로");
static_assert(std::is_same_v<decltype(1 | 2), int>, "정수는 그대로");
static_assert(!CanOr<yr::tnest::TNest, yr::tnest::TNest>::value, "using 없는 중첩 이름공간은 yr 바깥에서 E|E 가 안 잡힘");
static_assert(CanOr<BitFlags<yr::tnest::TNest>, yr::tnest::TNest>::value, "BitFlags 쪽 연산은 숨은 friend 라 잡힘");
namespace yr::tnest {
    // 중첩 이름공간 안에서는 바깥 yr 의 연산자가 보통 찾기로 잡힙니다.
    static_assert(std::is_same_v<decltype(TNest::M | TNest::N), BitFlags<TNest>>, "yr 안에서는 잡힘");
}

// ---- 값(constexpr)
constexpr FS AB = S::A | S::B;
static_assert(AB.bits() == 3, "E|E");
static_assert((S::A | S::B | S::C).bits() == 7, "F|E");
static_assert((S::C | AB).bits() == 7, "E|F");
static_assert((AB | (S::C | S::D)).bits() == 0x87, "F|F");
static_assert((AB | S::A) == AB && (S::A | S::A).bits() == 1 && (AB | (S::B | S::C)).bits() == 7, "겹치는 비트의 |");
static_assert((AB & S::B).bits() == 2 && (S::A & AB).bits() == 1 && (AB & S::C).bits() == 0, "&");
static_assert((S::A & S::A).bits() == 1 && (S::A & S::B).bits() == 0, "E&E");
static_assert((AB ^ S::B).bits() == 1 && (AB ^ S::C).bits() == 7 && (S::A ^ S::A).bits() == 0, "^");
static_assert((AB ^ (S::B | S::C)).bits() == 5, "F^F");
static_assert((~S::A).bits() == 0xFE && (~AB).bits() == 0xFC, "~ 는 바깥 비트까지");
static_assert((~FS{}).bits() == 0xFF && (~FS{}).any(), "~빈값은 모두 켜짐 — any 에 바로 쓰지 않는 까닭");
static_assert((~AB & (S::A | S::C)) == S::C, "& 로 거른 뒤 견줌");
static_assert(AB.any() && !FS{}.any() && FS(S::D).any(), "any");
static_assert(AB.has(S::A) && AB.has(S::B) && !AB.has(S::C) && !AB.has(S::D), "has");
static_assert(!FS(S::A).has(S::D) && FS(S::D).has(S::D), "has 높은 비트");
static_assert(!FS(S::B).has(S::BC) && !AB.has(S::BC) && (S::B | S::C).has(S::BC) && (AB | S::C).has(S::BC), "has 는 e 의 비트가 모두");
static_assert(AB == (S::B | S::A) && AB != S::A && S::A != AB && FS(S::A) == S::A && S::A == FS(S::A), "==·!=");
static_assert(FS{} == FS{} && !(FS{} != FS{}) && FS{}.bits() == 0, "빈 값");
static_assert((~yr::TWide::LO).bits() == ~uint64_t(1) && (yr::TWide::LO | yr::TWide::HI).bits() == (1ull | (1ull << 63)), "64비트");
static_assert(BitFlags<yr::TWide>(yr::TWide::HI).has(yr::TWide::HI) && !BitFlags<yr::TWide>(yr::TWide::LO).has(yr::TWide::HI), "64비트 has");
static_assert((~yr::TSigned::P).bits() == ~1 && (yr::TSigned::P | yr::TSigned::Q).bits() == ((1 << 30) | 1), "부호 있는 바탕");
static_assert((K::SHIFT | K::ALT).bits() == 0x101 && (~K::CTRL & K::ALT) == K::ALT, "yr::ui");

constexpr FS opEq(FS f, S a, S b, S c) { f |= a; f |= FS(b); f &= ~c; return f; }
constexpr FS opXor(FS f, S a) { f ^= a; f ^= FS(a) | S::D; return f; }
constexpr FS opAnd(FS f, S a) { f &= a; return f; }
constexpr FS opOrSame(FS f, S a) { f |= a; f |= FS(a); return f; }
constexpr FS opClear(FS f, S a) { f.clear(a); return f; }
constexpr FS opChain(FS f) { (f |= S::C) |= S::D; (f &= ~S::A) ^= S::B; return f; }
static_assert(opEq(FS{}, S::A, S::C, S::A).bits() == 4 && opEq(AB, S::D, S::C, S::B).bits() == 0x85, "|=·&=");
static_assert(opXor(AB, S::C).bits() == 0x83 && opXor(AB, S::A).bits() == 0x83, "^=");
static_assert(opOrSame(AB, S::A).bits() == 3 && opOrSame(FS{}, S::C).bits() == 4, "|= 겹침");
static_assert(opAnd(AB, S::B).bits() == 2 && opAnd(AB, S::C).bits() == 0, "&=");
static_assert(opClear(AB, S::A).bits() == 2 && opClear(AB, S::C).bits() == 3 && opClear(FS(S::D), S::D).bits() == 0, "clear");
static_assert(opChain(AB).bits() == 0x84, "op= 는 참조를 돌려줌");

// ---- yr 바깥 코드가 yr::ui 열거형을 쓰는 꼴(§3-1): 템플릿이 아닌 보통 함수에서 컴파일되는지.
static FK outsideUi(K a, K b) {
    FK f = a | b;
    f |= K::ALT;
    f &= ~K::SHIFT;
    f ^= a & b;
    if (f.has(K::CTRL) && f != K::CTRL) { f.clear(K::CTRL); }
    return f;
}

// ---- 실행 시험: 같은 값을 실행 중에 셈합니다.
static int g_checks = 0;
static int g_failed = 0;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); } } while (0)

int main() {
    volatile uint8_t in[4] = { 1, 2, 4, 0x80 };
    const S a = S(in[0]), b = S(in[1]), c = S(in[2]), d = S(in[3]);
    const FS ab = a | b;
    CHECK(ab.bits() == 3);
    CHECK((ab | c).bits() == 7 && (c | ab).bits() == 7 && (ab | (c | d)).bits() == 0x87);
    CHECK((ab & b).bits() == 2 && (a & ab).bits() == 1 && (ab & c).bits() == 0 && (a & b).bits() == 0);
    CHECK((ab ^ b).bits() == 1 && (ab ^ c).bits() == 7 && (a ^ a).bits() == 0 && (ab ^ (b | c)).bits() == 5);
    CHECK((~a).bits() == 0xFE && (~ab).bits() == 0xFC && (~FS{}).any());
    CHECK((~ab & (a | c)) == c);
    CHECK(ab.any() && !FS{}.any() && FS(d).any());
    CHECK(ab.has(a) && ab.has(b) && !ab.has(c) && !ab.has(d) && FS(d).has(d) && !FS(a).has(d));
    CHECK(ab == (b | a) && ab != a && a != ab && FS(a) == a && !(ab == a) && !(ab != ab));
    CHECK(opEq(FS{}, a, c, a).bits() == 4 && opEq(ab, d, c, b).bits() == 0x85);
    CHECK(opXor(ab, c).bits() == 0x83 && opXor(ab, a).bits() == 0x83 && opAnd(ab, b).bits() == 2 && opAnd(ab, c).bits() == 0);
    CHECK(opClear(ab, a).bits() == 2 && opClear(ab, c).bits() == 3 && opClear(FS(d), d).bits() == 0);
    CHECK(opChain(ab).bits() == 0x84);
    CHECK((ab | a) == ab && (a | a).bits() == 1 && opOrSame(ab, a).bits() == 3 && opOrSame(FS{}, c).bits() == 4);
    const S bc = S(uint8_t(in[1] | in[2]));
    CHECK(!FS(b).has(bc) && !ab.has(bc) && (b | c).has(bc));

    volatile uint64_t wide[2] = { 1, 1ull << 63 };
    const yr::TWide lo = yr::TWide(wide[0]), hi = yr::TWide(wide[1]);
    CHECK((~lo).bits() == ~uint64_t(1) && (lo | hi).bits() == (1ull | (1ull << 63)) && (lo | hi).has(hi) && !BitFlags<yr::TWide>(lo).has(hi));
    volatile int sg[2] = { 1, 1 << 30 };
    const yr::TSigned p = yr::TSigned(sg[0]), q = yr::TSigned(sg[1]);
    CHECK((~p).bits() == ~1 && (p | q).bits() == ((1 << 30) | 1) && !(p & q).any());

    volatile uint16_t ks[3] = { 1, 2, 0x100 };
    const K shift = K(ks[0]), ctrl = K(ks[1]);
    CHECK(outsideUi(shift, ctrl).bits() == 0x100);          // CTRL 은 has 뒤 clear
    CHECK(outsideUi(ctrl, ctrl).bits() == 0x100);           // ^= CTRL 로 CTRL 이 꺼져 clear 안 감
    CHECK(outsideUi(shift, shift).bits() == 0x101);

    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAIL" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
