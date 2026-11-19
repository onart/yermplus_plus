#ifndef YR_DEPTH_PYRAMID_H_
#define YR_DEPTH_PYRAMID_H_

// 깊이 피라미드(Hi-Z, spec-09c RT4c Q6): 깊이 텍스처의 수준 사슬. 텍셀마다 그 아래 영역의 깊이를 하나로 모읍니다 — 모으기 방향은 create 의
// DepthPyramidReduce(사용자 2026-11-19): FARTHEST(기본) = 가장 먼 깊이(역 Z 라 최소 저장 깊이, 뒤의 GPU 가림(백로그 I)에 보수적), NEAREST =
// 가장 가까운 깊이(최대, SSR(RT4e)의 Hi-Z 걷기 — 칸의 모든 면보다 광선이 앞에 있을 때만 건너뜀). 아래 "가장 먼"은 NEAREST 면 "가장 가까운".
//
//   수준    수준 0 = 원본과 같은 크기, 수준 k = 앞 수준의 반(축마다 max(1, 앞 >> 1)), 두 축이 모두 1 이 될 때까지(levelCount =
//           floor(log2(max(너비, 높이))) + 1). 수준 k 의 텍셀 (x, y) 는 앞 수준의 (2x, 2y)~(2x + 1, 2y + 1) 의 최소이고, 앞 수준의 그 축이
//           홀수면 마지막 열·행 텍셀이 2x + 2 열·행까지 더 모읍니다(남는 텍셀을 빠뜨리지 않음 — 보수적).
//   꼴      DepthPyramidLayout. 백엔드 능력으로 정해지는 같은 결과의 구현 갈래입니다(윗단이 고르지 않음, 사용자 2026-11-08·11-14):
//           MIPS  GfxFeature::STORAGE_TEXTURE 가 참(Vulkan·D3D11·D3D12·GL·WebGPU). R32_FLOAT 밉 텍스처 하나(밉 = 수준). 이 노드가 컴퓨트로
//                 짓습니다: depth_pyramid_copy.comp 가 원본을 밉 0 에, depth_pyramid_reduce.comp 가 밉 k − 1 을 저장 읽기해 밉 k 에(사이는
//                 ComputePass::memoryBarrier).
//           ATLAS 그 밖(GLES3·WebGL2 — 컴퓨트 없음). R32_FLOAT 렌더 타깃 아틀라스 하나: 수준 0 은 (0, 0), 수준 k ≥ 1 은 x = 원본 너비,
//                 y = 수준 1 ~ k − 1 높이의 합(levelRect). 아틀라스 크기 = (원본 너비 + 수준 1 너비) × max(원본 높이, 수준 1 이후 높이의 합).
//                 수준 사이 빈 곳은 0(먼 면). 한 텍스처에 앞 수준을 읽으며 그리면 피드백 루프라(WebGL2 는 그리기 거부), 수준 1 ~ n − 1 은
//                 각자 작은 R32F 타깃에 앞 수준을 읽어 그리고(depth_pyramid_reduce.frag, 수준 1 은 원본을 읽음), 끝 패스가 아틀라스에 수준마다
//                 사각형으로 옮겨 그립니다(depth_pyramid_atlas.frag, 수준 0 은 원본에서 바로 — 사용자 2026-11-15). 수준 타깃은 이 노드 안의
//                 패스 노드들이고 이 노드의 선행입니다(키 INTERNAL_KEY 부터, 윗단 선행 키는 그보다 작게). GL 계열은 제출 순서대로 돌아
//                 원본을 그린 노드와 수준 노드 사이에 동기화가 따로 들지 않습니다. 렌더 타깃 R32_FLOAT 는 GLES3 의 EXT_color_buffer_float
//                 (WebGL2 도 같은 이름)이 있어야 합니다 — 없으면 setSource 가 패스를 만들지 못해 false(Graphics::lastResult·lastReason).
//   입력    setSource: 깊이 텍스처(역 Z, 저장 깊이 0~1, 먼 면 0, 표본 1 — sampledAfter 깊이 타깃이나 R32_FLOAT 색). MSAA 면 G9b 깊이
//           resolve 결과(Vulkan·D3D·GL·WebGPU 는 DepthResolve::FARTHEST, GLES·WebGL 은 blit 이라 SAMPLE_ZERO 뿐)를 줍니다(spec-09c Q13,
//           다중 표본 텍스처는 감지하지 않음). 깊이 읽기는 texelFetch 뿐(WebGPU 는 #pragma yr_depth_load).
//   노드    이 노드(ComputeGraph)를 원본을 그린 노드 뒤, 읽는 노드 앞에 윗단이 겁니다. 원본을 다시 만들면(크기 바뀜) 새 텍스처로 setSource 를
//           다시 부릅니다(같은 크기면 자원을 그대로 두고 세트만 다시 만듦).
//   읽는 계약 셰이더 머리 src/shaders/scene/depth_pyramid.glsl: yrDepthPyramidLoad(텍스처, 샘플러, 텍셀, 수준, 원본 크기) — 꼴마다 판 하나씩
//           (YR_DEPTH_PYRAMID_ATLAS 를 정의하면 아틀라스 좌표, 아니면 textureLod 수준). 두 꼴이 같은 값을 짓습니다(spec-09c Q11 — 길 사이 차 0).
//   스레드  tick 스레드 전용(record 는 기록 콜백).

#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"
#include "../core/yr_array.h"

#include <cstdint>
#include "../core/yr_unique_ptr.h"

namespace yr {
    /// 피라미드 꼴(머리말 "꼴").
    enum class DepthPyramidLayout : uint8_t {
        MIPS,
        ATLAS,
    };

    /// 모으기 방향(머리말 첫 줄).
    enum class DepthPyramidReduce : uint8_t {
        FARTHEST,
        NEAREST,
    };

    /// 수준 하나의 자리(텍셀). MIPS 는 (0, 0, 수준 크기), ATLAS 는 아틀라스 안 사각형.
    struct DepthPyramidRect {
        uint32_t x = 0, y = 0, width = 0, height = 0;
    };

    /// 깊이 피라미드 노드(머리말). 복사·이동하지 않습니다.
    class DepthPyramid final : public ComputeGraph, ComputeRecorder {
    public:
        /// ATLAS 꼴의 수준 노드가 이 노드에 걸리는 선행 키의 시작(수준 k 는 INTERNAL_KEY + k). 윗단 선행 키는 이보다 작게 둡니다.
        static constexpr int INTERNAL_KEY = 1 << 24;

        DepthPyramid();
        ~DepthPyramid() override;
        DepthPyramid(const DepthPyramid&) = delete;
        DepthPyramid& operator=(const DepthPyramid&) = delete;

        /// 꼴을 정하고(머리말 "꼴") 모으기 방향의 셰이더·샘플러를 만듭니다. 이미 같은 방향으로 만들었으면 true, 다른 방향이면 알린 뒤 false.
        /// 실패면 알린 뒤 false(DEVICE_LOST 는 조용히).
        bool create(DepthPyramidReduce reduce = DepthPyramidReduce::FARTHEST);
        bool isCreated() const noexcept { return static_cast<bool>(pointSampler); }
        /// 꼴(create 전이면 MIPS).
        DepthPyramidLayout layout() const noexcept { return pyramidLayout; }
        /// 모으기 방향(create 전이면 FARTHEST).
        DepthPyramidReduce reduce() const noexcept { return pyramidReduce; }

        /// 원본 깊이(머리말 "입력"). 빈 핸들이면 자원을 놓고 돌지 않습니다. 만들기 전이면 알린 뒤 false. 크기가 처음이거나 바뀌면 자원을
        /// 새로 만들고(핸들이 바뀜), 만들지 못하면 false(Graphics::lastResult·lastReason, 자원 없음 — 돌지 않음).
        bool setSource(const Texture& depth);
        const Texture& getSource() const noexcept { return source; }

        /// 피라미드 텍스처(MIPS = 밉 텍스처, ATLAS = 아틀라스). 원본이 없으면 빈 핸들. 자원을 새로 만들면 핸들이 바뀌므로 쓸 때마다 다시 읽습니다.
        const Texture& texture() const noexcept { return pyramid; }
        /// 수준 수·원본 크기(원본이 없으면 0).
        uint32_t levelCount() const noexcept { return levels; }
        uint32_t baseWidth() const noexcept { return width; }
        uint32_t baseHeight() const noexcept { return height; }
        /// 수준 k 의 자리. 수준 수 이상이면 0 사각형.
        DepthPyramidRect levelRect(uint32_t level) const noexcept;

        /// 들고 있는 GPU 자원의 바이트 합(측정용): 피라미드 + ATLAS 의 수준 타깃. 만들 때 준 크기로 셉니다.
        uint64_t memorySize() const;

    private:
        /// ATLAS 의 수준 노드 하나(수준 1 ~ n − 1 의 줄이기, 끝의 모음). 기록 콜백으로 주인의 그리기를 부릅니다.
        struct LevelNode final : PassRecorder {
            DepthPyramid* owner = nullptr;
            uint32_t level = 0;                  // 줄이기 수준(1 ~ n − 1), 모음이면 0
            UniquePtr<PassGraph> node;
            void record(RenderPass& pass) override;
        };

        /// 원본 크기에 맞춰 자원을 새로 만듦(꼴마다).
        bool fit();
        /// 원본을 읽는 세트(원본이 바뀌면)를 다시 만듦.
        bool makeSourceSets();
        void record(ComputePass& pass) override;
        void recordLevel(RenderPass& pass, uint32_t level);
        void recordAtlas(RenderPass& pass);

        DepthPyramidLayout pyramidLayout = DepthPyramidLayout::MIPS;
        DepthPyramidReduce pyramidReduce = DepthPyramidReduce::FARTHEST;
        Texture source;
        Texture pyramid;
        uint32_t width = 0, height = 0, levels = 0;
        uint32_t atlasWidth = 0, atlasHeight = 0;
        Sampler pointSampler;
        // MIPS
        ShaderModule copyShader, reduceShader;
        ComputePipeline copyPipeline, reducePipeline;
        ShaderResourceSet copySourceSet;                 // 세트 0: 원본 + 점 샘플러
        ShaderResourceSet copyDestinationSet;            // 복사 세트 1(밉 0)
        Array<ShaderResourceSet> sourceSets;      // 줄이기 세트 0: sourceSets[k] = 밉 k − 1(k = 1 ~ n − 1, 0 칸은 비움)
        Array<ShaderResourceSet> destinationSets; // 줄이기 세트 1: 밉 k
        // ATLAS
        ShaderModule vertexShader, reduceFragment, atlasFragment;
        Pipeline reducePipe, atlasPipe;
        UniquePtr<LevelNode[]> levelNodes;         // 수준 1 ~ n − 1(levelNodes[k − 1], 기록 콜백이 주소를 들므로 배열을 옮기지 않음)
        LevelNode atlasNode;                             // 모음(아틀라스 패스)
        Array<ShaderResourceSet> readSets;         // readSets[k] = 수준 k 를 읽는 세트(0 = 원본)
        bool running = false;
    };
}

#endif // YR_DEPTH_PYRAMID_H_
