#ifndef YR_HAIR_DRAW_SIM_H_
#define YR_HAIR_DRAW_SIM_H_

// 그리기로 도는 헤어 시뮬(spec-33, STRUCTURE 노드 HAIR_BATCH): 컴퓨트·저장 버퍼가 없는 백엔드(GLES 3.0·WebGL 2)의 길. HairBatch 가 안에서 씁니다.
// 상태(자리·속도)를 RGBA32_UINT 텍스처 두 벌에 두고 번갈아 읽고 씁니다. 머리 전부가 한 텍스처라 머리 수와 상관없이 단계마다 패스 하나,
// 묶인 머리가 있으면 셋(묶음까지 · 묶음 자리 · 모으기와 꼬리)입니다. 식은 컴퓨트와 같은 파일(hair_sim_node.glsl)입니다.
// 아직 움직임 제한과 덮개는 보지 않습니다. tick 스레드 전용.

#include "../core/yr_array.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"
#include "../core/yr_unique_ptr.h"

#include <cstdint>

namespace yr {

    class HairDrawSim final {
    public:
        static constexpr uint32_t SOURCE_WIDTH = 1024, STATE_GUIDES = 32;   // hair_draw.glsl
        static constexpr uint32_t MAX_STEPS = 8, MAX_TIES = 8;

        HairDrawSim() = default;
        HairDrawSim(const HairDrawSim&) = delete;
        HairDrawSim& operator=(const HairDrawSim&) = delete;

        /// 셰이더와 파이프라인. 실패는 알리고 false.
        bool create();
        /// 원본을 바꿈(uvec4 칸들, hair_data.glsl).
        bool setSource(const void* cells, uint32_t count);
        /// 머리 heads 개, 머리마다 기준 가닥 guides 개, 머리 값 한 줄 rowCells 칸. 상태를 새로 만들었으면 *remade 가 true — 모든 머리를 정지 자세로 되돌려야 함.
        bool reserve(uint32_t heads, uint32_t guides, uint32_t rowCells, bool* remade);
        /// 이번 프레임의 할 일: 머리 값 rows(머리마다 한 줄)를 올리고 user 앞에 돌 패스들을 겁니다. steps 는 가장 많은 단계 수
        /// (0 이면 정지 자세로 되돌리기만), ties 는 묶인 머리가 있는가.
        bool commit(GfxGraph* user, const void* rows, uint32_t heads, uint32_t steps, bool ties);
        /// 할 일이 없음: 걸어 둔 패스들을 뗌.
        void idle(GfxGraph* user);

        uint32_t guides() const noexcept { return guidesPerHead; }
        /// 원본·머리 값, 지금의 자리·속도, 묶음 자리.
        const Texture& source() const noexcept { return sourceTexture; }
        const Texture& headRows() const noexcept { return headTexture; }
        Texture place() const { return state[current].colorTarget(0); }
        Texture speed() const { return state[current].colorTarget(1); }
        Texture tie() const { return tiePass.colorTarget(0); }

    private:
        enum class Kind : uint8_t { ROOT, TIE, TAIL };
        struct Stage final : PassRecorder {
            HairDrawSim* owner = nullptr;
            Kind kind = Kind::ROOT;
            uint32_t from = 0;                 // 읽는 벌
            uint32_t left = 0;                 // 남은 단계 수
            bool first = false, armed = false;
            UniquePtr<PassGraph> node;
            void record(RenderPass& pass) override;
        };
        /// 헤어 노드의 선행 자리. 다른 선행보다 먼저.
        static constexpr int KEY = -0x40000000;

        ShaderModule vertex, rootFragment, tieFragment, tailFragment;
        Pipeline pipelines[3];                 // Kind 순서
        Texture sourceTexture, headTexture;
        RenderPass state[2], tiePass;
        ShaderResourceSet dataSet, stateSets[2], tieSet;
        Array<UniquePtr<Stage>> stages;
        uint32_t linked = 0;                   // user 에 걸어 둔 수
        uint32_t current = 0;                  // 새 상태가 있는 벌
        uint32_t headCapacity = 0, guidesPerHead = 0, rowCells = 0;
        bool dataDirty = true;
    };
}

#endif
