#ifndef YR_VERTEX_LAYOUT_H_
#define YR_VERTEX_LAYOUT_H_

// 정점 꼴의 지문(MeshVertexLayout). 메시 애셋(yr_mesh_asset.h)이 만들고 씬(yr_scene.h, SceneGeometry::vertexLayout)이 값으로 들고 다닙니다.
// 애셋 관리자 사슬 없이 넣을 수 있게 따로 둡니다(spec-22, 규칙 20).

#include <cstdint>

#include "yr_gfx_resource.h"
#include "yr_mesh_format.h"

namespace yr {

    /// 정점 꼴의 지문: 보폭 + 속성 표(의미·형식·성분 수·정규화·오프셋). 52 바이트 값이라 복사해 들고 다닙니다(SceneGeometry::vertexLayout 이
    /// 디버그 대조에 씀, yr_scene.h). 보폭 0 이면 비었음(대조하지 않음).
    struct MeshVertexLayout {
        struct Entry {
            uint8_t semantic;     // VertexSemantic
            uint8_t type;         // VertexType
            uint8_t components;   // 1~4
            uint8_t normalized;   // 0·1
            uint16_t offset;
        };
        Entry entries[VERTEX_SEMANTIC_COUNT] = {};
        uint16_t stride = 0;
        uint8_t count = 0;

        bool empty() const noexcept { return stride == 0; }
        /// 속성 하나를 붙입니다. 칸이 다 찼거나 보폭·오프셋이 16 비트를 넘으면 false(그대로 둠). 보폭은 따로 정합니다.
        bool add(VertexSemantic semantic, VertexType type, uint32_t components, bool normalized, uint32_t offset) noexcept;
        /// 그 의미의 칸. 없으면 nullptr.
        const Entry* find(VertexSemantic semantic) const noexcept;
        /// 파이프라인의 정점 흐름이 이 꼴로 읽히는가: 보폭이 같고, 파이프라인 속성마다 오프셋·성분 수·형식·정규화(정수 형식만)가 같은 칸이
        /// 있음. 의미는 보지 않습니다(파이프라인 속성은 location 만 가짐). 비었으면 false.
        bool matches(const PipelineCreationOptions& pipeline) const noexcept;
        /// 두 꼴이 같은가(보폭과 칸들, 칸 순서 무관 — 의미가 같은 칸끼리).
        bool operator==(const MeshVertexLayout& o) const noexcept;
        bool operator!=(const MeshVertexLayout& o) const noexcept { return !(*this == o); }
    };
}

#endif
