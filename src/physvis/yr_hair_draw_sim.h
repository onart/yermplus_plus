#ifndef YR_HAIR_DRAW_SIM_H_
#define YR_HAIR_DRAW_SIM_H_

// 그리기로 도는 헤어 시뮬(spec-33, STRUCTURE 노드 HAIR_BATCH): 컴퓨트·저장 버퍼가 없는 백엔드(GLES 3.0·WebGL 2)의 길. HairBatch 가 안에서 씁니다.
// 상태(자리·속도)를 RGBA32_UINT 텍스처 두 벌에 두고 번갈아 읽고 씁니다. 머리 전부가 한 텍스처라 머리 수와 상관없이 단계마다 패스 셋
// (가닥을 SPAN 마디씩), 묶인 머리가 있으면 다섯(묶음까지 · 묶음 자리 · 모으기 · 그 뒤 둘)입니다. 식은 컴퓨트와 같은 파일(hair_sim_node.glsl)입니다.
// 이어서 이번에 그릴 머리의 가닥을 패스 넷(다발의 갈라짐 · 한가운데 · 가닥 점 · 다발 상태)으로 펴고, 그리기의 정점 셰이더가 그 텍스처를 바로 읽습니다.
// 움직임 제한과 덮개도 컴퓨트와 같습니다. 셰이더는 필요한 것만큼 나눠 두고 도는 머리에 맞춰 고릅니다(Limits).
// tick 스레드 전용.

#include "../core/yr_array.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"
#include "../core/yr_unique_ptr.h"

#include <cstdint>

namespace yr {

    class HairDrawSim final {
    public:
        static constexpr uint32_t SOURCE_WIDTH = 1024, STATE_GUIDES = 32, CLUMPS_ROW = 32, STRANDS_ROW = 80;   // hair_texels.glsl
        static constexpr uint32_t MAX_STEPS = 8, MAX_TIES = 8;

        /// 걸어 둔 패스들이 다 돌았음을 받는 쪽(컴퓨트 노드의 콜백이 없는 백엔드라 마지막 패스가 알림). 기록 중에 불립니다.
        class Listener {
        public:
            virtual void drawSimRan() = 0;
        protected:
            ~Listener() = default;
        };

        HairDrawSim() = default;
        ~HairDrawSim();
        HairDrawSim(const HairDrawSim&) = delete;
        HairDrawSim& operator=(const HairDrawSim&) = delete;

        /// 셰이더와 파이프라인. 실패는 알리고 false.
        bool create();
        /// 원본을 바꿈(uvec4 칸들, hair_data.glsl).
        bool setSource(const void* cells, uint32_t count);
        /// 머리 heads 개, 머리마다 기준 가닥 guides 개, 머리 값 한 줄 rowCells 칸. 상태를 새로 만들었으면 *remade 가 true — 모든 머리를 정지 자세로 되돌려야 함.
        bool reserve(uint32_t heads, uint32_t guides, uint32_t rowCells, bool* remade);
        /// 가닥 점 칸 slots 개(그리는 머리마다 하나), 칸마다 다발 clumps·가닥 strands 개. 새로 만들었으면 *remade 가 true — 모두 다시 펴야 함.
        bool reservePoints(uint32_t slots, uint32_t clumps, uint32_t strands, bool* remade);
        /// 칸 slot 의 첫 줄들(hair_texels.glsl 의 rows).
        uint32_t rowsOf(uint32_t slot) const noexcept { return slot * strandRows | slot * clumpRows << 16; }

        /// 도는 머리들의 움직임 제한: 없음, 모자(KEEP_IN)뿐, 미는 것도.
        enum class Limits : uint8_t { NONE, HAT, PUSH };
        struct Work {
            bool moves = false;        // 시뮬을 돌림
            uint32_t steps = 0;        // 가장 많은 단계 수(0 이면 정지 자세로 되돌리기만)
            bool ties = false;         // 묶인 머리가 있음
            Limits limits = Limits::NONE;   // 움직이는 머리들의 것
            bool judges = false;       // 덮개의 뒤를 판정할 머리가 있음
            uint32_t builds = 0;       // 가닥을 펼 머리 수(머리 값의 vary.z 가 그 차례)
            bool all = false;          // 그것이 점 칸 전부라 앞 내용이 필요 없음
            bool buildLimits = false, buildCovers = false;   // 펼 머리에 움직임 제한·덮개가 있음
        };
        /// 이번 프레임의 할 일: 머리 값 rows(머리마다 한 줄)를 올리고 user 앞에 돌 패스들을 겁니다. 다 돌면 listener 에 알립니다.
        bool commit(GfxGraph* user, Listener* listener, const void* rows, uint32_t heads, const Work& work);
        /// 할 일이 없음: 걸어 둔 패스들을 뗌.
        void idle(GfxGraph* user);

        /// 칸 slot 의 다발 clumps 개를 읽음(HairBatch::readClumps 의 꼴). commit 뒤에 부르고, 이번 그래프가 돈 뒤의 것을 받습니다. 만들지 못하면 알리고 false.
        bool readClumps(GfxGraph* user, uint32_t slot, uint32_t clumps, ReadbackCallback callback, void* to);

        uint32_t guides() const noexcept { return guidesPerHead; }
        /// 그리기의 세트 0 에 넣을 것(hair_points.glsl). 원본이나 점을 다시 만들면 바뀝니다.
        static constexpr uint32_t DRAW_TEXTURES = 5;
        void drawTextures(Texture (&out)[DRAW_TEXTURES]) const;

    private:
        enum class Kind : uint8_t { ROOT, TIE, TAIL, REST, SPLIT, CENTER, STRAND, CLUMP };
        /// 셰이더와 파이프라인. 제한·덮개의 것은 쓰는 머리가 있을 때만 — 폰은 안 쓰는 갈래도 비쌈(hair_sim.glsl).
        enum Program : uint32_t { ROOT_NONE, ROOT_HAT, ROOT_PUSH, ROOT_JUDGE, TIES, TAIL_NONE, TAIL_HAT, TAIL_PUSH, REST_NONE, REST_HAT, REST_PUSH, COPIES, SPLITS, CENTERS, STRANDS, STRANDS_LIMIT, STRANDS_COVER, CLUMPS, PROGRAMS };
        struct Stage final : PassRecorder {
            HairDrawSim* owner = nullptr;
            Kind kind = Kind::ROOT;
            Program program = ROOT_NONE;
            uint32_t from = 0;                 // 읽는 벌
            uint32_t left = 0;                 // 남은 단계 수
            uint32_t begin = 1, end = 0;       // 시뮬: 첫 마디와 마지막 마디
            uint32_t columns[2] = {};          // 시뮬: 셈할 첫 칸과 마지막 칸. 나머지는 그대로 넘김
            uint32_t heads = 0;                // 펼 머리 수
            bool first = false, armed = false;
            Listener* last = nullptr;          // 마지막 패스면 알릴 곳
            UniquePtr<PassGraph> node;
            void record(RenderPass& pass) override;
        };
        /// 다발 읽기 하나. 읽기가 가 있는 동안 이 객체가 없어지면 저 혼자 남아 콜백을 마치고 지워짐.
        struct Read {
            enum class State : uint8_t { IDLE, WANTED, COPIED, ASKED } state = State::IDLE;
            CopyTarget targets[2];             // 한가운데, 상태
            uint32_t row = 0, cells = 0;       // 다발 텍스처의 첫 줄, 다발 × 마디
            ReadbackCallback callback = nullptr;
            void* user = nullptr;
            Array<uint8_t> bytes;
            uint32_t arrived = 0;
            GfxResult result = GfxResult::OK;
            bool orphan = false;
            template <uint32_t PART> static void onPart(const ReadbackResult& r, void* self);
        };
        /// 복사(COPY)와, 그것이 쓴 것을 읽어 달라는 일(ASK — 노드 안의 읽기는 앞 노드까지의 것을 봄).
        struct Copier final : TransferRecorder {
            HairDrawSim* owner = nullptr;
            bool asks = false;
            TransferGraph node;
            void record(TransferPass& pass) override;
        };
        /// 아직 돌지 않은 읽기를 실패로 끝냄(원본이 바뀜).
        void dropReads();
        void linkReads(uint32_t count);

        /// 헤어 노드의 선행 자리. 다른 선행보다 먼저.
        static constexpr int KEY = -0x40000000, READ_KEY = KEY + 0x100;

        ShaderModule vertex, stripVertex, buildVertex, fragments[PROGRAMS];
        Pipeline pipelines[PROGRAMS];
        Texture sourceTexture, headTexture;
        RenderPass state[2], tiePass;
        RenderPass buildPasses[4][2];          // SPLIT 부터. [1] = 앞 내용을 이어받는 것(일부만 펼 때)
        ShaderResourceSet dataSet, stateSets[2], tieSet;
        ShaderResourceSet buildSets[3];        // CENTER 부터: 앞 패스가 낸 것
        Array<UniquePtr<Stage>> stages;
        Array<UniquePtr<Read>> reads;
        Copier copier, asker;
        bool readLinked = false;               // user 에 copier·asker 를 걸었음
        uint32_t linked = 0;                   // user 에 걸어 둔 수
        uint32_t current = 0;                  // 새 상태가 있는 벌
        uint32_t headCapacity = 0, guidesPerHead = 0, rowCells = 0;
        uint32_t slotCapacity = 0, strandRows = 0, clumpRows = 0;
        bool dataDirty = true;
    };
}

#endif
