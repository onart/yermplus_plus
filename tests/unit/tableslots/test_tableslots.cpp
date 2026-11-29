// 자원 표 칸 할당(spec-34 IBc, src/core/yr_texture_table_slots.h) 단위 시험. tests/unit/tableslots/build.bat 이 MSVC 로 직접 빌드합니다.
//   처음 내주는 순서(0, 1, 2, …), 다 쓰면 NONE, 비운 칸은 표시가 끝나기 전에는 다시 내주지 않음(지연 재사용), reclaim 은 끝난 표시만 돌림
//   (표시가 섞여 있어도), 돌린 칸은 나중에 돌린 것부터 내줌, 쓰지 않는 칸·칸 수 밖 release 는 거짓, init 이 상태를 지움을 봅니다.

#include "yr_texture_table_slots.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

using yr::detail::TextureTableSlots;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

int main() {
    // 처음: 모두 빈 칸, 0 부터 차례로
    TextureTableSlots s;
    s.init(4);
    CHECK(s.count() == 4);
    CHECK(s.freeCount() == 4);
    CHECK(s.pendingCount() == 0);
    CHECK(!s.used(0));
    CHECK(s.acquire() == 0);
    CHECK(s.acquire() == 1);
    CHECK(s.acquire() == 2);
    CHECK(s.acquire() == 3);
    CHECK(s.acquire() == TextureTableSlots::NONE);
    CHECK(s.used(0) && s.used(3));
    CHECK(!s.used(4));
    CHECK(s.freeCount() == 0);

    // 지연 재사용: 비운 칸은 표시가 끝나기 전에는 다시 내주지 않음
    CHECK(s.release(1, 10));
    CHECK(!s.used(1));
    CHECK(s.pendingCount() == 1);
    CHECK(s.acquire() == TextureTableSlots::NONE);
    CHECK(s.reclaim(9) == 0);
    CHECK(s.acquire() == TextureTableSlots::NONE);
    CHECK(s.reclaim(10) == 1);
    CHECK(s.pendingCount() == 0);
    CHECK(s.freeCount() == 1);
    CHECK(s.acquire() == 1);
    CHECK(s.used(1));

    // 잘못된 release: 빈 칸·이미 비운 칸·칸 수 밖은 거짓, 상태 그대로
    CHECK(s.release(2, 20));
    CHECK(!s.release(2, 21));
    CHECK(!s.release(7, 21));
    CHECK(!s.release(TextureTableSlots::NONE, 21));
    CHECK(s.pendingCount() == 1);

    // 표시가 섞인 대기: 끝난 것만 돌림(순서와 무관)
    CHECK(s.release(0, 30));
    CHECK(s.release(3, 15));
    CHECK(s.pendingCount() == 3);   // 2(20)·0(30)·3(15)
    CHECK(s.reclaim(20) == 2);      // 2·3
    CHECK(s.pendingCount() == 1);
    CHECK(s.freeCount() == 2);
    // 돌린 칸은 나중에 돌린 것부터: 돌린 순서는 대기 순서(2 다음 3) → 3 이 먼저
    CHECK(s.acquire() == 3);
    CHECK(s.acquire() == 2);
    CHECK(s.acquire() == TextureTableSlots::NONE);
    CHECK(s.reclaim(UINT64_MAX) == 1);
    CHECK(s.acquire() == 0);

    // 표시 0(아직 한 번도 쓰지 않은 표)은 끝난 번호 0 에서 바로 돌아옴
    TextureTableSlots z;
    z.init(1);
    CHECK(z.acquire() == 0);
    CHECK(z.release(0, 0));
    CHECK(z.reclaim(0) == 1);
    CHECK(z.acquire() == 0);

    // init 이 이전 상태를 지움
    s.init(2);
    CHECK(s.count() == 2);
    CHECK(s.freeCount() == 2);
    CHECK(s.pendingCount() == 0);
    CHECK(!s.used(0) && !s.used(1));
    CHECK(s.acquire() == 0);

    // 칸 0 개
    TextureTableSlots e;
    e.init(0);
    CHECK(e.count() == 0);
    CHECK(e.acquire() == TextureTableSlots::NONE);
    CHECK(!e.release(0, 1));

    std::printf("tableslots: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
