#ifndef YR_TEST_CONTAINERS_COMMON_H_
#define YR_TEST_CONTAINERS_COMMON_H_

// CONTAINERS 노드 CPU 단위 시험의 공용 틀: CHECK, 고정 씨앗 난수, 생성·소멸을 세는 원소 타입.
// 각 그릇 시험(test_*.cpp)은 같은 연산 줄을 std 짝과 나란히 돌리고 걸음마다 내용을 견줍니다.

#include <cstdint>
#include <cstdio>
#include <cstdlib>

// ---------------------------------------------------------------- 시험 틀

extern int g_checks;
extern int g_failed;
extern bool g_stopFirst;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)
/// 무작위 줄 안에서 실패하면 몇 번째 걸음·어느 연산인지 함께 찍습니다.
#define CHECK_STEP(step, op, ...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: step %d op %d: %s\n", __FILE__, __LINE__, int(step), int(op), #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

/// 고정 씨앗 난수(splitmix64).
struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed) {}
    uint64_t next() {
        uint64_t z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    /// [0, n)
    uint32_t below(uint32_t n) { return n ? uint32_t(next() % n) : 0; }
};

// ---------------------------------------------------------------- 세는 원소

/// 살아 있는 Tracked·TrackedU 수(생성 + 1, 소멸 - 1)와 죽은 객체를 건드린 횟수(이중 소멸·소멸된 것을 읽기·덮어쓰기).
extern long g_live;
extern long g_bad;

/// 복사·이동 되는 세는 원소. magic 으로 살아 있는지 봅니다(소멸 뒤 DEAD — volatile 이라 최적화가 지우지 않음).
struct Tracked {
    static constexpr uint32_t ALIVE = 0x5EEDCAFEu;
    static constexpr uint32_t DEAD = 0xDEADDEADu;
    int v;
    volatile uint32_t magic;

    Tracked() : v(0), magic(ALIVE) { ++g_live; }
    explicit Tracked(int x) : v(x), magic(ALIVE) { ++g_live; }
    Tracked(const Tracked& o) : v(o.v), magic(ALIVE) {
        alive(o);
        ++g_live;
    }
    Tracked(Tracked&& o) noexcept : v(o.v), magic(ALIVE) {
        alive(o);
        o.v = -1;   // 이동된 쪽 표시
        ++g_live;
    }
    Tracked& operator=(const Tracked& o) {
        alive(*this);
        alive(o);
        v = o.v;
        return *this;
    }
    Tracked& operator=(Tracked&& o) noexcept {
        alive(*this);
        alive(o);
        const int t = o.v;
        o.v = -1;
        v = t;
        return *this;
    }
    ~Tracked() {
        alive(*this);
        magic = DEAD;
        --g_live;
    }
    bool operator==(const Tracked& o) const { return v == o.v; }
    static void alive(const Tracked& t) {
        if (t.magic != ALIVE) { ++g_bad; }
    }
};

/// 이동만 되는 세는 원소(깊은 복사는 clone() — 컨테이너의 clone 이 cloneOf 로 이것을 부르는지 봄).
struct TrackedU {
    int v;
    volatile uint32_t magic;
    static long clones;

    explicit TrackedU(int x = 0) : v(x), magic(Tracked::ALIVE) { ++g_live; }
    TrackedU(const TrackedU&) = delete;
    TrackedU& operator=(const TrackedU&) = delete;
    TrackedU(TrackedU&& o) noexcept : v(o.v), magic(Tracked::ALIVE) {
        alive(o);
        o.v = -1;
        ++g_live;
    }
    TrackedU& operator=(TrackedU&& o) noexcept {
        alive(*this);
        alive(o);
        const int t = o.v;
        o.v = -1;
        v = t;
        return *this;
    }
    ~TrackedU() {
        alive(*this);
        magic = Tracked::DEAD;
        --g_live;
    }
    TrackedU clone() const {
        alive(*this);
        ++clones;
        return TrackedU(v);
    }
    bool operator==(const TrackedU& o) const { return v == o.v; }
    static void alive(const TrackedU& t) {
        if (t.magic != Tracked::ALIVE) { ++g_bad; }
    }
};

inline int valOf(int x) { return x; }
inline int valOf(const Tracked& t) { return t.v; }
inline int valOf(const TrackedU& t) { return t.v; }

// 각 그릇 시험(파일마다 하나 이상)
void testArray();
void testString();
void testHashMap();
void testMap();
void testDeque();
void testPiecewise();
void testPtrMap();
void testTicketVector();
void testPair();

#endif
