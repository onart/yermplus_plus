#ifndef YR_LINE_WARP_BLEND_H_
#define YR_LINE_WARP_BLEND_H_

// 선 채우기 결과로 두 원본을 비틀어 섞기(SI-H4, RDTA 쓰임새): LineFill(yr_line_fill_gpu.h)이 채운 픽셀마다 (uA, vA, uB, vB) 를 텍스처 좌표로
// 써서 원본 둘(A·B)을 표본하고 t 로 섞어 렌더 타깃 텍스처에 그립니다. 사이 그림(inbetween)의 선마다 꼭짓점 값으로 "이 점은 A 의 어디·
// B 의 어디" 를 주면, 선 사이 빈 픽셀은 조화 채우기로 매끄럽게 잇습니다.
//
//   장     field: 픽셀마다 vec4(uA, vA, uB, vB) 인 저장 버퍼(LineFill::output, channels = 4), 행 우선 i = y × width + x. 단위는 원본 텍스처의
//          픽셀 연속 좌표(yr_line_fill.h 「좌표」와 같은 규약 — 픽셀 (x, y) 의 중심이 (x + 0.5, y + 0.5))이고, 표본 좌표는 그 값 ÷ 원본 크기.
//          그래서 장 = 픽셀 중심이면 원본을 그대로 옮깁니다. 원본 밖은 가장자리로 붙음(CLAMP_TO_EDGE).
//   섞기   색 = mix(A(uvA), B(uvB), t), 표본은 쌍선형(밉 0 만 — textureLod 0). 성분은 알베도 하나(법선은 나중). sRGB 원본이면 선형에서 섞고,
//          출력 포맷이 sRGB 면 다시 부호화합니다(하드웨어 변환).
//   칸     (spec-47b MK1) 장은 칸 slots 개를 잇댄 것이어도 됨(LineFill 단위 — 칸 s 는 픽셀 s × width × height 부터). 덮개 cover(LineWarpCover —
//          픽셀마다 영역 비트)를 주면 켜진 가장 높은 비트 r 의 칸 r(가장 앞 영역)을, 비트가 없는 픽셀은 바탕 칸 baseSlot 을 씁니다. baseSlot 이
//          음수면 장 대신 항등(장 = 픽셀 중심 — A·B 를 비틀지 않고 t 로 섞음). 덮개가 없으면 모든 픽셀이 바탕 칸(기본 0 — 칸 하나 장의 옛 꼴).
//   가림   (spec-47b MK2) 덮개가 있으면 섞기의 B 무게를 덮개의 면으로 정합니다(yr_line_warp_cover.h 「납작」·「믿음」): 고른 칸의 넓이 없음 짝
//          폐선 안이면 넓이 있는 쪽 100%, 아니면 w = t·cB / ((1 − t)·cA + t·cB). 덮개가 없거나 항등 픽셀은 t.
//   접힘   장의 야코비안 det J ≤ 0 인 픽셀(선이 꼬여 사이 그림이 원본을 뒤집어 읽음)은 고치지 않고 그대로 그립니다(사용자 2026-12-06 「감지·통계만」).
//          lineWarpCountFolds 가 CPU 에서 셉니다(시험·측정용 — 장을 읽어 와서).
//   그리기 전체 화면 삼각형 하나(정점 scene/line_warp_blend.vert, 조각 scene/line_warp_blend.frag), gl_FragCoord 행 = 장의 행 = 출력 텍스처 메모리 행.
//          세트 0 = 원본 둘·쌍선형 샘플러, 세트 1 = 장, 세트 2 = 덮개(없으면 안의 빈 버퍼)(저장 버퍼는 세트마다 하나). 준고급
//          GfxFeature::STORAGE_BUFFER 가 있어야 합니다(GLES3·WebGL2 는 create 가 false).
//   출력   output(): 장과 같은 크기, 포맷은 부르는 쪽이 고름(RGBA8_UNORM·RGBA8_SRGB·RGBA16_FLOAT, 기본 RGBA8_SRGB — 포맷마다 파이프라인을
//          처음 쓸 때 만듦). 크기·포맷이 바뀌면 패스를 새로 만들어 핸들이 바뀝니다.
//   노드   이 노드 ← 안의 패스 노드(키 INTERNAL_KEY). 윗단은 장을 만드는 노드(LineFill)를 키 < INTERNAL_KEY 선행으로 겁니다.
//   메모리 출력 텍스처 하나(픽셀 × 4 또는 8 바이트). 장·원본은 부르는 쪽 것.
//   스레드 tick 스레드 전용(record 는 기록 콜백).

#include "../core/yr_exec_graph.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"

#include <cstdint>
#include "../core/yr_unique_ptr.h"

namespace yr {
    /// 입력(머리말 「장」). field·a·b 가 모두 비면 자원을 놓습니다.
    struct LineWarpBlendInput {
        /// 픽셀마다 vec4(uA, vA, uB, vB), 칸 slots 개(머리말 「칸」). 크기는 slots × width × height × 16 바이트 이상이어야 합니다(감지하지 않음).
        StorageBuffer field;
        /// 장의 칸 수(1 이상).
        uint32_t slots = 1;
        /// 픽셀마다 uint 영역 비트(LineWarpCover::output, width × height 개 이상 — 감지하지 않음). 비면 모든 픽셀이 바탕 칸.
        StorageBuffer cover;
        /// 덮개 비트가 없는 픽셀의 칸(< slots), 음수면 항등(머리말 「칸」).
        int32_t baseSlot = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        /// 원본 A·B(2D, 샘플링 가능한 색 포맷). 크기는 서로 달라도 됩니다.
        Texture a;
        Texture b;
        /// 출력 포맷(RGBA8_UNORM·RGBA8_SRGB·RGBA16_FLOAT).
        TextureFormat format = TextureFormat::RGBA8_SRGB;
    };

    /// 비틀어 섞기 노드(머리말). 복사·이동하지 않습니다.
    class LineWarpBlend final : public ExecGraph {
    public:
        /// 안의 패스 노드가 이 노드의 선행으로 들어가는 키(윗단 선행 키는 이보다 작게).
        static constexpr int INTERNAL_KEY = 1 << 24;

        LineWarpBlend();
        ~LineWarpBlend() override;
        LineWarpBlend(const LineWarpBlend&) = delete;
        LineWarpBlend& operator=(const LineWarpBlend&) = delete;

        /// 셰이더·샘플러를 만듭니다. 이미 만들었으면 true, 기능 없음(STORAGE_BUFFER)이면 false(알리지 않음 — Graphics::supports 로 먼저
        /// 물을 일). 실패면 알린 뒤 false(DEVICE_LOST 는 조용히).
        bool create();
        bool isCreated() const noexcept { return created; }

        /// 입력(머리말 「장」·「출력」). 크기·포맷이 처음이거나 바뀌면 패스를 새로 만들고(output() 핸들이 바뀜) 같으면 세트만 다시 만듭니다.
        /// 만들기 전·일부만 빔·크기 0·포맷이 셋 밖이면 알린 뒤 false(그대로 둠). 패스·파이프라인·세트를 만들지 못하면 false(Graphics::lastResult,
        /// 자원을 놓음).
        bool setInput(const LineWarpBlendInput& input);
        const LineWarpBlendInput& getInput() const noexcept { return input; }

        /// 섞는 비율 t(0 = A, 1 = B, [0, 1] 유한). 밖이면 알린 뒤 그대로 둠. 기본 0.
        void setBlend(float t);
        float getBlend() const noexcept { return blend; }

        /// 결과(머리말 「출력」). 입력 전이면 빈 핸들.
        const Texture& output() const noexcept { return outputTexture; }
        /// 렌더 패스(색 타깃 0 은 copySource — createColorCopyTarget, 시험·측정용). 입력 전이면 빈 핸들.
        const RenderPass& renderPass() const noexcept { return pass; }
        /// 안의 패스 노드(copyColorAfter — 시험·측정용). 입력 전이면 nullptr.
        PassGraph* passNode() const noexcept { return stage.node.get(); }
        /// 들고 있는 GPU 자원의 바이트 합(머리말 「메모리」).
        uint64_t memorySize() const;

    private:
        struct StageNode final : PassRecorder {
            LineWarpBlend* owner = nullptr;
            UniquePtr<PassGraph> node;
            void record(RenderPass& pass) override;
        };
        void release();

        static constexpr uint32_t FORMAT_COUNT = 3;   // RGBA8_UNORM·RGBA8_SRGB·RGBA16_FLOAT
        LineWarpBlendInput input;
        float blend = 0.0f;
        ShaderModule vertexShader, fragmentShader;
        Pipeline pipelines[FORMAT_COUNT];   // 포맷마다 처음 쓸 때
        Sampler linearSampler;
        StageNode stage;
        RenderPass pass;
        ShaderResourceSet textureSet;      // 세트 0: 원본 A·B·쌍선형 샘플러
        ShaderResourceSet fieldSet;        // 세트 1: 장
        ShaderResourceSet coverSet;        // 세트 2: 덮개(입력에 없으면 emptyCover)
        StorageBuffer emptyCover;          // 덮개가 없을 때 세트 2 에 묶는 칸 하나(읽지 않음)
        Texture outputTexture;
        uint32_t width = 0, height = 0;
        uint32_t formatIndex = 0;
        bool created = false;
    };

    /// 장(field, 픽셀마다 float 4 = uA, vA, uB, vB, 행 우선)의 접힘 수(머리말 「접힘」). 앞 차분 야코비안으로 픽셀 (x, y)(x < width − 1,
    /// y < height − 1)마다 det = ∂u/∂x·∂v/∂y − ∂u/∂y·∂v/∂x 가 ≤ 0 이면 셉니다(A·B 따로). 크기가 2 미만이면 0. 그래픽스를 쓰지 않습니다.
    void lineWarpCountFolds(const float* field, uint32_t width, uint32_t height, uint32_t* foldsA, uint32_t* foldsB) noexcept;
}

#endif // YR_LINE_WARP_BLEND_H_
