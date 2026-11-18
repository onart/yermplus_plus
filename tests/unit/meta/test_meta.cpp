// 템플릿 도우미(META 노드: yr_tmp.h·yr_type_id.h) CPU 단위 시험. tests/unit/meta/build.bat 이 MSVC 로 직접 빌드합니다.
//   YR_DECLARE_MEM_SIG_CHECKER: 시그니처 일치·반환 변환·void 반환·오버로드·인자 불일치·const·lvalue 기준·없는 멤버.
//   YR_DECLARE_MEM_CHECKER: 멤버 함수·데이터·정적 멤버는 있음, 오버로드·없는 것은 없음.
//   tmp::has_clone_v·detail::cloneOf(clone() 이 있으면 그것, 없으면 복사 생성)·Own 값.
//   typeId<T>(): 타입마다 다르고 같은 타입은 같음(cv·포인터·별칭 포함), 다른 번역 단위(meta_tu2.cpp)에서도 같은 값.
// 대부분 static_assert 라 컴파일이 시험의 큰 몫입니다.

#include "yr_tmp.h"
#include "yr_type_id.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <type_traits>

using namespace yr;

// ---------------------------------------------------------------- 시험 틀

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

// ---------------------------------------------------------------- 시험 타입

namespace mt {
    YR_DECLARE_MEM_SIG_CHECKER(update);
    YR_DECLARE_MEM_SIG_CHECKER(draw);
    YR_DECLARE_MEM_SIG_CHECKER(consume);
    YR_DECLARE_MEM_CHECKER(update);
    YR_DECLARE_MEM_CHECKER(value);
    YR_DECLARE_MEM_CHECKER(make);
    YR_DECLARE_MEM_CHECKER(draw);
}

struct Entity {};
struct Derived : Entity {};

struct Updater {
    int update(size_t, const Entity&) { return 1; }
    int value = 0;
    static Updater make() { return {}; }
};
struct Overloaded {
    void draw(int) {}
    void draw(const char*) {}
};
struct ConstOnly {
    long update(int) const { return 0; }
};
struct RvalueOnly {
    void consume() && {}
};
struct VoidRet {
    void update(int) {}
};
struct PtrRet {
    Derived* update(int) { return nullptr; }
};
struct DefaultArg {
    int update(int, int = 0) { return 0; }
};
struct Empty {};

// 시그니처 검사
static_assert(mt::has_update_v<Updater, int(size_t, const Entity&)>);
static_assert(mt::has_update_v<Updater, void(size_t, const Entity&)>);     // void 는 반환을 보지 않음
static_assert(mt::has_update_v<Updater, long(size_t, const Entity&)>);     // 반환 변환
static_assert(mt::has_update_v<Updater, int(int, Derived)>);               // 인자 변환(호출식 기준)
static_assert(!mt::has_update_v<Updater, int*(size_t, const Entity&)>);    // 반환이 변환되지 않음
static_assert(!mt::has_update_v<Updater, int(size_t)>);                    // 인자 수가 다름
static_assert(!mt::has_update_v<Updater, int(const char*, const Entity&)>);
static_assert(!mt::has_update_v<Empty, void()>);
static_assert(mt::has_draw_v<Overloaded, void(int)>);                      // 오버로드도 잡힘
static_assert(mt::has_draw_v<Overloaded, void(const char*)>);
static_assert(!mt::has_draw_v<Overloaded, void(Entity)>);
static_assert(mt::has_update_v<ConstOnly, long(int)>);                     // const 멤버도 lvalue 로 부를 수 있음
static_assert(mt::has_update_v<const ConstOnly, long(int)>);
static_assert(!mt::has_update_v<const Updater, int(size_t, const Entity&)>);   // const 객체에서 비 const 멤버는 안 됨
static_assert(!mt::has_consume_v<RvalueOnly, void()>);                     // lvalue 기준이라 && 멤버는 안 잡힘
static_assert(mt::has_update_v<VoidRet, void(int)>);
static_assert(!mt::has_update_v<VoidRet, int(int)>);                       // void 를 int 로 못 바꿈
static_assert(mt::has_update_v<PtrRet, Entity*(int)>);                     // 파생 포인터 → 기반 포인터
static_assert(!mt::has_update_v<PtrRet, Updater*(int)>);
static_assert(mt::has_update_v<DefaultArg, int(int)>);                     // 기본 인자도 호출식으로 잡힘
static_assert(mt::has_update_v<DefaultArg, int(int, int)>);
static_assert(std::is_base_of_v<std::true_type, mt::has_update<Updater, int(size_t, const Entity&)>>);
static_assert(std::is_base_of_v<std::false_type, mt::has_update<Empty, void()>>);

// 멤버가 있는가
static_assert(mt::has_member_update_v<Updater>);
static_assert(mt::has_member_value_v<Updater>);    // 데이터 멤버
static_assert(mt::has_member_make_v<Updater>);     // 정적 멤버 함수
static_assert(!mt::has_member_value_v<Empty>);
static_assert(!mt::has_member_draw_v<Overloaded>);   // 오버로드는 주소가 모호 → false
static_assert(mt::has_member_update_v<ConstOnly>);
static_assert(!mt::has_member_update_v<Empty>);

// clone 검사와 cloneOf
static int g_clones = 0;
static int g_copies = 0;
struct WithClone {
    int v = 0;
    WithClone() = default;
    explicit WithClone(int x) : v(x) {}
    WithClone(const WithClone&) = delete;
    WithClone& operator=(const WithClone&) = delete;
    WithClone(WithClone&&) noexcept = default;
    WithClone clone() const { ++g_clones; return WithClone(v); }
};
struct CopyOnly {
    int v = 0;
    CopyOnly() = default;
    explicit CopyOnly(int x) : v(x) {}
    CopyOnly(const CopyOnly& o) : v(o.v) { ++g_copies; }
};
struct CloneWrongType {
    int clone() const { return 0; }   // T 로 바뀌지 않는 clone()
    CloneWrongType() = default;
    CloneWrongType(const CloneWrongType&) { ++g_copies; }
};
static_assert(tmp::has_clone_v<WithClone, WithClone()>);
static_assert(!tmp::has_clone_v<CopyOnly, CopyOnly()>);
static_assert(!tmp::has_clone_v<CloneWrongType, CloneWrongType()>);
static_assert(!tmp::has_clone_v<int, int()>);
static_assert(std::is_same_v<decltype(detail::cloneOf(std::declval<const WithClone&>())), WithClone>);

// Own
static_assert(std::is_same_v<std::underlying_type_t<Own>, uint8_t>);
static_assert(Own::UNIQUE != Own::DEEP_COPY && Own::DEEP_COPY != Own::COW && Own::UNIQUE != Own::COW);

// typeId 를 다른 번역 단위에서(meta_tu2.cpp)
struct SharedTag;
size_t tu2TypeIdInt();
size_t tu2TypeIdSharedTag();
size_t tu2TypeIdEntity();

// ---------------------------------------------------------------- 실행 시험

static void testCloneOf() {
    g_clones = g_copies = 0;
    const WithClone a(5);
    WithClone b = detail::cloneOf(a);
    CHECK(b.v == 5 && g_clones == 1);
    const CopyOnly c(6);
    CopyOnly d = detail::cloneOf(c);
    CHECK(d.v == 6 && g_copies == 1);
    const CloneWrongType w;
    CloneWrongType w2 = detail::cloneOf(w);   // clone() 이 T 를 주지 않으면 복사 생성
    (void)w2;
    CHECK(g_copies == 2);
    CHECK(detail::cloneOf(7) == 7);
}

template<class T>
using Alias = T;

static void testTypeId() {
    const size_t i = typeId<int>();
    const size_t u = typeId<unsigned>();
    const size_t ci = typeId<const int>();
    const size_t ip = typeId<int*>();
    const size_t e = typeId<Entity>();
    const size_t d = typeId<Derived>();
    const size_t tag = typeId<SharedTag>();   // 불완전 타입도 됨
    const size_t fn = typeId<int(int)>();
    const size_t v = typeId<void>();
    const size_t ids[] = { i, u, ci, ip, e, d, tag, fn, v };
    const int n = int(sizeof(ids) / sizeof(ids[0]));
    bool distinct = true;
    bool nonzero = true;
    for (int a = 0; a < n; ++a) {
        nonzero = nonzero && ids[a] != 0;
        for (int b = a + 1; b < n; ++b) { distinct = distinct && ids[a] != ids[b]; }
    }
    CHECK(nonzero);
    CHECK(distinct);
    // 같은 타입은 같은 값(여러 번, 별칭)
    CHECK(typeId<int>() == i && typeId<int>() == i);
    CHECK(typeId<Alias<int>>() == i);
    CHECK(typeId<std::remove_const_t<const int>>() == i);
    CHECK(typeId<Entity>() == e);
    // 다른 번역 단위
    CHECK(tu2TypeIdInt() == i);
    CHECK(tu2TypeIdSharedTag() == tag);
    CHECK(tu2TypeIdEntity() == e);
}

int main() {
    testCloneOf();
    testTypeId();
    std::printf("meta: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
