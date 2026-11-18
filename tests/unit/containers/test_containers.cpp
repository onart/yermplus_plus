// CONTAINERS 노드(STRUCTURE.txt) CPU 단위 시험. tests/unit/containers/build.bat 이 MSVC(또는 clang-cl)로 직접 빌드합니다.
//   그릇마다 고정 씨앗 무작위 연산 줄(넣기·빼기·찾기·자람·비우기·복제·이동·돌기)을 std 짝과 나란히 돌리고 걸음마다 내용을 견줍니다.
//   원소는 Tracked(생성·소멸 셈 + 살아 있는지 표시)라 새는 것·이중 소멸·소멸된 원소 건드리기를 잡습니다.
//   경계: 빈 그릇·원소 하나·reserve 뒤 자람·자기 대입·이동된 쪽 상태(API 가 정한 것만).
// 파일: test_array(Array·InlineArray·FIXED·DeepCopy·CowArray) · test_string(String·StringView·StringHash) · test_hash_map(HashMap·HashSet)
//       · test_map(Map·Set·MultiMap) · test_deque(Deque 두 판) · test_misc(Piecewise·PtrMap·TicketVector·Pair).
// 실패는 "FAIL 파일:줄: 식" 으로 찍고 끝 코드 1. YR_STOP_FIRST 를 두면 첫 실패에서 멈춥니다.

#include "test_common.h"

#include "../../../src/core/yr_log.h"

int g_checks = 0;
int g_failed = 0;
bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
long g_live = 0;
long g_bad = 0;
long TrackedU::clones = 0;

namespace {
    struct Part {
        const char* name;
        void (*run)();
    };
}

int main() {
    const Part parts[] = {
        { "array", &testArray },
        { "string", &testString },
        { "hash_map", &testHashMap },
        { "map", &testMap },
        { "deque", &testDeque },
        { "piecewise", &testPiecewise },
        { "ptrmap", &testPtrMap },
        { "ticket_vector", &testTicketVector },
        { "pair", &testPair },
    };
    for (const Part& p : parts) {
        const int c0 = g_checks, f0 = g_failed;
        p.run();
        // 각 부분이 끝나면 세는 원소가 모두 사라져 있어야 함
        CHECK(g_live == 0);
        CHECK(g_bad == 0);
        if (g_live != 0 || g_bad != 0) {
            std::printf("  %s: live=%ld bad=%ld\n", p.name, g_live, g_bad);
            g_live = 0;
            g_bad = 0;
        }
        std::printf("  %-14s %6d checks, %d failed\n", p.name, g_checks - c0, g_failed - f0);
    }
    std::printf("containers: %d checks, %d failed, %u alerts\n", g_checks, g_failed, unsigned(yr::debugAlertCount()));
    return g_failed ? 1 : 0;
}
