// 간접 인자 구조체(spec-34 IBa, yr_gfx_resource.h) 배치 단위 시험. tests/unit/indirectargs/build.bat 이 MSVC 로 직접 빌드합니다.
//   DrawIndirectArgs 16 B·DrawIndexedIndirectArgs 20 B·DispatchIndirectArgs 12 B, 필드 오프셋이 Vulkan·D3D·GL·WebGPU 의 공통 배치
//   (VkDrawIndirectCommand·VkDrawIndexedIndirectCommand·VkDispatchIndirectCommand 순서)와 같은지, 정렬이 4 인지, 배열로 이으면 틈이 없는지,
//   vertexOffset 이 부호 있는 32 비트인지 봅니다. 셰이더가 uint 배열로 쓰는 꼴(dispatchindirect_args.comp)과 바이트로 맞는지도 봅니다.

#include "yr_gfx_resource.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <type_traits>

using namespace yr;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

int main() {
    // 크기·정렬
    CHECK(sizeof(DrawIndirectArgs) == 16);
    CHECK(sizeof(DrawIndexedIndirectArgs) == 20);
    CHECK(sizeof(DispatchIndirectArgs) == 12);
    CHECK(alignof(DrawIndirectArgs) == 4);
    CHECK(alignof(DrawIndexedIndirectArgs) == 4);
    CHECK(alignof(DispatchIndirectArgs) == 4);
    CHECK(std::is_trivially_copyable<DrawIndirectArgs>::value);
    CHECK(std::is_trivially_copyable<DrawIndexedIndirectArgs>::value);
    CHECK(std::is_trivially_copyable<DispatchIndirectArgs>::value);
    CHECK(std::is_standard_layout<DrawIndirectArgs>::value);
    CHECK(std::is_standard_layout<DrawIndexedIndirectArgs>::value);
    CHECK(std::is_standard_layout<DispatchIndirectArgs>::value);

    // 필드 오프셋(공통 배치 순서)
    CHECK(offsetof(DrawIndirectArgs, vertexCount) == 0);
    CHECK(offsetof(DrawIndirectArgs, instanceCount) == 4);
    CHECK(offsetof(DrawIndirectArgs, firstVertex) == 8);
    CHECK(offsetof(DrawIndirectArgs, firstInstance) == 12);
    CHECK(offsetof(DrawIndexedIndirectArgs, indexCount) == 0);
    CHECK(offsetof(DrawIndexedIndirectArgs, instanceCount) == 4);
    CHECK(offsetof(DrawIndexedIndirectArgs, firstIndex) == 8);
    CHECK(offsetof(DrawIndexedIndirectArgs, vertexOffset) == 12);
    CHECK(offsetof(DrawIndexedIndirectArgs, firstInstance) == 16);
    CHECK(offsetof(DispatchIndirectArgs, x) == 0);
    CHECK(offsetof(DispatchIndirectArgs, y) == 4);
    CHECK(offsetof(DispatchIndirectArgs, z) == 8);
    CHECK((std::is_same<decltype(DrawIndexedIndirectArgs::vertexOffset), int32_t>::value));
    CHECK((std::is_same<decltype(DrawIndirectArgs::vertexCount), uint32_t>::value));

    // 기본값은 모두 0(그리지 않음 — 축 3 의 0 칸 규약과 같은 뜻)
    {
        const DrawIndirectArgs d;
        const DrawIndexedIndirectArgs e;
        const DispatchIndirectArgs g;
        CHECK(d.vertexCount == 0 && d.instanceCount == 0 && d.firstVertex == 0 && d.firstInstance == 0);
        CHECK(e.indexCount == 0 && e.instanceCount == 0 && e.firstIndex == 0 && e.vertexOffset == 0 && e.firstInstance == 0);
        CHECK(g.x == 0 && g.y == 0 && g.z == 0);
    }

    // 배열로 이으면 틈 없음(stride 0 = 구조체 크기와 같은 뜻)
    {
        DrawIndexedIndirectArgs a[3];
        CHECK(reinterpret_cast<const uint8_t*>(&a[1]) - reinterpret_cast<const uint8_t*>(&a[0]) == 20);
        CHECK(sizeof(a) == 60);
    }

    // 셰이더가 uint 배열로 쓴 바이트와 같음(음수 vertexOffset 은 2 의 보수)
    {
        const uint32_t words[5] = { 6u, 3u, 9u, 0xFFFFFFFCu, 0u };
        DrawIndexedIndirectArgs e;
        std::memcpy(&e, words, sizeof(e));
        CHECK(e.indexCount == 6 && e.instanceCount == 3 && e.firstIndex == 9 && e.vertexOffset == -4 && e.firstInstance == 0);
        const uint32_t dw[3] = { 4u, 3u, 1u };
        DispatchIndirectArgs g;
        std::memcpy(&g, dw, sizeof(g));
        CHECK(g.x == 4 && g.y == 3 && g.z == 1);
        DrawIndirectArgs d{ 6, 4, 2, 0 };
        uint32_t back[4] = {};
        std::memcpy(back, &d, sizeof(d));
        CHECK(back[0] == 6 && back[1] == 4 && back[2] == 2 && back[3] == 0);
    }

    // 간접 용도 표시는 기본 꺼짐(지금 저장 버퍼의 뜻을 바꾸지 않음)
    {
        const StorageBufferCreationOptions o;
        CHECK(!o.indirect);
    }

    std::printf("indirectargs: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
