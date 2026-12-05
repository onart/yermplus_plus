// unit/scripting_perf(spec-37 JIe 성능 시험): 구운 스크립트 부품(units/perf/wave.yrs 의 ScriptWave)과 같은 일을 하는 C++ 부품(CppWave)의
// update 시간 비교. 엔티티 N 개에 한 부품씩 붙여 Updator::update(16ms) 한 번(= 전 원소 update 한 순회)을 프레임마다 재고, C++·스크립트 차례를
// 번갈아 여러 판 돌려 판마다 중앙값 → 판 중앙값들의 중앙값 비(스크립트 / C++)가 1.10 이하여야 통과(생성 코드의 쓸데없는 복사·감싸기 검사).
// 먼저 두 부품이 같은 프레임 뒤 같은 값을 내는지(같은 일을 재는지) 봅니다. Release(/O2) 전용 — build.bat.
// 2026-12-05 첫 잼: 비 1.052(C++ 7.04·스크립트 7.41 ns). 차는 호출 꼴 — CppWave::update 는 클래스 안이라 Manager 순회에 인라인되고, 스크립트 몸은
// 생성 .cpp(다른 TU, #line·다시 짓기 분리 때문)라 엔티티마다 호출 하나. CppWave::update 를 noinline 으로 두면 비 0.999(둘 다 7.40) — 몸 자체는 같음.

#include "core/yr_generic_update.h"
#include "core/yr_update.h"
#include "core/yr_time.h"
#include "core/yr_array.h"
#include "math/yr_math.h"
#include "wave.yrs.h"   // 생성 헤더(굽기 단위 perf 의 산출 폴더가 include 경로)

#include <cmath>
#include <cstdio>

static int g_checks = 0;
static int g_failed = 0;
#define CHECK(c) do { ++g_checks; if (!(c)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

namespace perf {
    /// ScriptWave 와 같은 칸·같은 몸을 손으로 쓴 C++ 부품(사용자가 C++ 로 쓸 꼴).
    struct CppWave {
        yr::vec3 base{ 0, 0, 0 };
        yr::vec3 velocity{ 1, 0.5f, 0.25f };
        float amplitude = 0.5f;
        float period = 2;
        float time = 0;
        yr::vec3 pos{ 0, 0, 0 };
        void update(size_t dt, const yr::Entity&) {
            time += float(double(dt) * 1e-9);
            yr::vec3 p = base + velocity * time;
            p.y = p.y + amplitude * std::sin(time * 6.2831853f / period);
            pos = p;
        }
    };
}

/// 엔티티 n 개에 T 를 붙이고 프레임마다 Updator::update 한 번을 잼(소멸 때 엔티티를 죽이고 거둠).
template<class T>
class Bench {
public:
    explicit Bench(uint32_t n) {
        for (uint32_t i = 0; i < n; ++i) {
            yr::Entity e;
            e.addComponent<T>();
            entities_.pushBack(e);
        }
    }
    ~Bench() {
        for (yr::Entity& e : entities_) { e.destroy(); }
        for (int i = 0; i < 4; ++i) { yr::Updator::update(yr::Duration::ms(16)); }
    }
    /// 데움 warm 프레임 뒤 frames 프레임의 한 프레임 시간(나노초) 중앙값.
    int64_t median(int warm, int frames) {
        for (int i = 0; i < warm; ++i) { yr::Updator::update(yr::Duration::ms(16)); }
        yr::Array<int64_t> times;
        for (int i = 0; i < frames; ++i) {
            const yr::TimePoint t0 = yr::TimePoint::now();
            yr::Updator::update(yr::Duration::ms(16));
            times.pushBack((yr::TimePoint::now() - t0).nanoseconds());
        }
        // 삽입 정렬(작은 표)
        for (size_t i = 1; i < times.size(); ++i) {
            const int64_t v = times[i];
            size_t j = i;
            while (j > 0 && times[j - 1] > v) {
                times[j] = times[j - 1];
                --j;
            }
            times[j] = v;
        }
        return times[times.size() / 2];
    }
    const yr::Entity& first() const { return entities_[0]; }
private:
    yr::Array<yr::Entity> entities_;
};

int main() {
    // 1) 같은 일인지: 같은 프레임 수 뒤 pos 가 같음
    {
        yr::Entity c;
        auto cp = c.addComponent<perf::CppWave>();
        yr::Entity s;
        auto sp = s.addComponent<perf::ScriptWave>();
        for (int i = 0; i < 37; ++i) { yr::Updator::update(yr::Duration::ms(16)); }
        CHECK(cp && sp);
        if (cp && sp) {
            CHECK(std::fabs(cp->time - sp->time) <= 1e-6f && cp->time > 0.5f);
            CHECK(std::fabs(cp->pos.x - sp->pos.x) <= 1e-5f && std::fabs(cp->pos.y - sp->pos.y) <= 1e-5f && std::fabs(cp->pos.z - sp->pos.z) <= 1e-5f);
        }
        c.destroy();
        s.destroy();
        for (int i = 0; i < 4; ++i) { yr::Updator::update(yr::Duration::ms(16)); }
    }

    // 2) 시간: 판마다 C++ → 스크립트 차례로, 판 중앙값들의 중앙값
    const uint32_t N = 20000;
    const int ROUNDS = 7, WARM = 30, FRAMES = 150;
    int64_t cpp[ROUNDS];
    int64_t script[ROUNDS];
    for (int r = 0; r < ROUNDS; ++r) {
        {
            Bench<perf::CppWave> b(N);
            cpp[r] = b.median(WARM, FRAMES);
        }
        {
            Bench<perf::ScriptWave> b(N);
            script[r] = b.median(WARM, FRAMES);
        }
        std::printf("round %d: cpp %.2f ns/entity, script %.2f ns/entity\n", r, double(cpp[r]) / N, double(script[r]) / N);
    }
    for (int i = 1; i < ROUNDS; ++i) {
        for (int j = i; j > 0 && cpp[j - 1] > cpp[j]; --j) {
            const int64_t t = cpp[j];
            cpp[j] = cpp[j - 1];
            cpp[j - 1] = t;
        }
        for (int j = i; j > 0 && script[j - 1] > script[j]; --j) {
            const int64_t t = script[j];
            script[j] = script[j - 1];
            script[j - 1] = t;
        }
    }
    const double c = double(cpp[ROUNDS / 2]) / N, s = double(script[ROUNDS / 2]) / N;
    const double ratio = s / c;
    std::printf("median: cpp %.2f ns/entity, script %.2f ns/entity, ratio %.3f (limit 1.10)\n", c, s, ratio);
    CHECK(ratio <= 1.10);

    yr::Updator::finalize();
    std::printf("%s: %d checks, %d failed\n", g_failed ? "FAIL" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
