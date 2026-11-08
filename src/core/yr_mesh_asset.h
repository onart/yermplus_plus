#ifndef YR_MESH_ASSET_H_
#define YR_MESH_ASSET_H_

// 구운 메시(.yrmesh, 꼴은 yr_mesh_format.h)의 애셋(spec-07b K6a). gfx 의 Mesh 하나 + 속성 표·부분·경계·LOD 단계·CPU 사본.
//
//   assets.addLoader<MeshAsset>();
//   assets.load<MeshAsset>("models/box.yrmesh", [](AssetRef<MeshAsset> m, AssetLoadResult r, uint32_t detail) {
//       if (m) { const MeshPart& p = m->part(0, 0); geometry(m->mesh(), p.first, p.count); }   // 실패의 detail 은 MeshAsset::Result
//   });
//
// 작업 스레드: 검사 + 표·CPU 사본 꺼내기(MeshAsset::open). 관리자 스레드(create, 프레임 맨 앞): Graphics::createMesh(고정 메시).
// 올린 뒤 GPU 판 바이트는 버리고, CPU 사본은 남깁니다. 불변입니다(애셋에서 온 리소스).
//
// 정점 꼴은 굽는 때 정해지고 런타임은 바꾸지 않습니다. 파이프라인의 정점 꼴과 맞는지는 matchesVertexLayout 으로 봅니다.
// 어느 LOD 단계를 그릴지는 윗단이 고릅니다(엔진이 거리로 바꾸지 않음).

#include <cstdint>
#include <utility>
#include <vector>

#include "yr_asset_manager.h"
#include "yr_gfx_resource.h"
#include "yr_mesh_format.h"

namespace yr {

    /// 속성 표 한 줄.
    struct MeshVertexAttribute {
        VertexSemantic semantic;
        VertexType type;
        /// 성분 수 1~4.
        uint32_t components;
        bool normalized;
        /// 정점 시작에서의 바이트 위치.
        uint32_t offset;
    };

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

    /// 부분 하나(glTF primitive 하나): 인덱스 범위와 머티리얼 칸.
    struct MeshPart {
        uint32_t first;
        uint32_t count;
        uint32_t materialSlot;
        MeshBounds bounds;
    };

    /// LOD 단계 하나. 부분별 범위는 MeshAsset::part(단계, 부분).
    struct MeshLod {
        /// 이 단계의 기하 오차(메시 지역 단위). 단계 0 은 0.
        float error;
    };

    class MeshAsset {
    public:
        enum class Result {
            OK,
            /// 머리·표·자료가 파일보다 김.
            TRUNCATED,
            /// .yrmesh 식별자가 아님.
            BAD_MAGIC,
            /// 모르는 형식 판. 다시 굽습니다.
            BAD_VERSION,
            /// 값이 맞지 않음(속성이 보폭 밖·겹친 의미·위치 형식이 POSITION 과 다름, 범위가 인덱스 밖, 인덱스가 정점 밖, 파일이 내용보다 김 등).
            CORRUPT,
            /// 메시 생성 실패. Graphics::lastResult()·lastReason() 을 보십시오.
            GRAPHICS,
        };

        MeshAsset() = default;
        MeshAsset(MeshAsset&&) noexcept = default;
        MeshAsset& operator=(MeshAsset&&) noexcept = default;
        MeshAsset(const MeshAsset&) = delete;
        MeshAsset& operator=(const MeshAsset&) = delete;

        /// 바이트를 맡아 검사하고 표·CPU 사본을 꺼냅니다. 아무 스레드에서나 됩니다. 실패하면 out 은 건드리지 않습니다.
        static Result open(std::vector<uint8_t>&& bytes, MeshAsset* out);
        /// GPU 판을 올립니다(고정 메시). tick 스레드. GPU 판이 없으면 아무것도 하지 않고 OK. 올리면 GPU 판 바이트를 버립니다.
        /// 실패하면 GRAPHICS 이고 바이트는 그대로 둡니다.
        Result createMesh();

        /// GPU 메시. GPU 판이 없거나 아직 올리지 않았으면 빈 핸들.
        const Mesh& mesh() const noexcept { return mesh_; }
        /// 파일에 GPU 판이 있음.
        bool hasGpu() const noexcept { return hasGpu_; }

        uint32_t vertexCount() const noexcept { return vertexCount_; }
        uint32_t vertexStride() const noexcept { return vertexStride_; }
        uint32_t indexCount() const noexcept { return indexCount_; }
        /// GPU 판의 인덱스 바이트 수 2·4.
        uint32_t indexSize() const noexcept { return indexSize_; }
        uint32_t positionOffset() const noexcept { return positionOffset_; }
        MeshPositionFormat positionFormat() const noexcept { return positionFormat_; }

        const MeshVertexAttribute* attributes() const noexcept { return attributes_.data(); }
        uint32_t attributeCount() const noexcept { return uint32_t(attributes_.size()); }
        /// 그 의미의 속성. 없으면 nullptr.
        const MeshVertexAttribute* findAttribute(VertexSemantic semantic) const noexcept;
        /// 정점 꼴의 지문. GPU 판이 없으면 비었음.
        const MeshVertexLayout& vertexLayout() const noexcept { return layout_; }
        /// vertexLayout().matches(pipeline). GPU 판이 없으면 false.
        bool matchesVertexLayout(const PipelineCreationOptions& pipeline) const noexcept { return layout_.matches(pipeline); }

        /// 메시 전체(단계 0) 경계.
        const MeshBounds& bounds() const noexcept { return bounds_; }
        uint32_t materialSlotCount() const noexcept { return materialSlotCount_; }
        uint32_t partCount() const noexcept { return partCount_; }
        uint32_t lodCount() const noexcept { return uint32_t(lods_.size()); }
        const MeshLod& lod(uint32_t level) const noexcept { return lods_[level]; }
        /// 단계 level 의 부분 index. level < lodCount(), index < partCount().
        const MeshPart& part(uint32_t level, uint32_t index) const noexcept { return parts_[size_t(level) * partCount_ + index]; }

        /// CPU 사본이 있음.
        bool hasCpuCopy() const noexcept { return !cpuPositions_.empty(); }
        /// 위치 vertexCount() × float 3. 사본이 없으면 nullptr.
        const float* cpuPositions() const noexcept { return cpuPositions_.empty() ? nullptr : cpuPositions_.data(); }
        /// 인덱스 indexCount() × uint32(모든 단계, part 의 범위 그대로). 사본이 없으면 nullptr.
        const uint32_t* cpuIndices() const noexcept { return cpuIndices_.empty() ? nullptr : cpuIndices_.data(); }

    private:
        /// 올리기 전의 파일 바이트(GPU 판 자리는 gpuOffset_). 올리면 비웁니다.
        std::vector<uint8_t> bytes_;
        size_t gpuOffset_ = 0;
        Mesh mesh_;
        std::vector<MeshVertexAttribute> attributes_;
        MeshVertexLayout layout_;
        std::vector<MeshLod> lods_;
        std::vector<MeshPart> parts_;
        std::vector<float> cpuPositions_;
        std::vector<uint32_t> cpuIndices_;
        MeshBounds bounds_{};
        uint32_t vertexCount_ = 0, vertexStride_ = 0, indexCount_ = 0, indexSize_ = 4;
        uint32_t positionOffset_ = 0, partCount_ = 0, materialSlotCount_ = 0;
        MeshPositionFormat positionFormat_ = MeshPositionFormat::FLOAT3;
        bool hasGpu_ = false;
    };

    /// 실패의 세부 값은 MeshAsset::Result.
    template<> struct AssetLoader<MeshAsset> {
        static constexpr AssetType TYPE = AssetType::MESH;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = MeshAsset;
        static bool dependencies(const std::vector<uint8_t>&, std::vector<AssetId>*, uint32_t*) { return true; }
        static bool decode(std::vector<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            const MeshAsset::Result r = MeshAsset::open(std::move(bytes), out);
            *detail = uint32_t(r);
            return r == MeshAsset::Result::OK;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, MeshAsset* out, uint32_t* detail) {
            const MeshAsset::Result r = staged.createMesh();
            *detail = uint32_t(r);
            if (r != MeshAsset::Result::OK) { return false; }
            *out = std::move(staged);
            return true;
        }
    };
}

#endif // YR_MESH_ASSET_H_
