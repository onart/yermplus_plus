#ifndef YR_HAIR_GROOM_H_
#define YR_HAIR_GROOM_H_

// 머리 모양(spec-33 H1, STRUCTURE 노드 HAIR_GROOM): 적은 기준 가닥(HairGuide)과, 두피 전체에 뿌린 가닥·다발의 뿌리(HairRoot)입니다.
// 가닥 점은 여기 없습니다 — GPU 가 기준 가닥을 섞어 만듭니다(HairBatch).
//
//   grow      머리 타원체의 두피 영역에 기준 가닥을 고르게 심고 기본 모양(앞 가르마·아래로 떨어지는 머리)으로 기릅니다. 정지 자세 하나.
//   scatter   가닥·다발의 뿌리를 뿌리고, 뿌리마다 가까운 기준 가닥 여섯과 무게, 가닥마다 다발을 정합니다. 기준 가닥 뒤에 부릅니다.
//             가닥은 다발 차례로 늘어놓아 다발 하나의 가닥이 이어진 구간입니다(first·count).
//
// 묶음(HairTie): 가닥은 묶여도 뿌리에서 끝까지 한 줄이고 길이도 그대로입니다. 묶음은 그 줄에 이미 있는 마디(TIE_NODE 번째)들을 서로 잇는 것이고, 뒤에
// 마디가 새로 붙지 않습니다. 자리는 머리 타원체와 상관없는 머리 좌표의 점이며, 정지 자세를 기를 때만 쓰입니다 — 시뮬에서는 이어진 마디들이
// 움직인 결과가 묶음의 자리입니다(hair_sim.comp).
//
// 머리의 꼴: 타원체(headRadii)이거나, setHeadMesh 로 준 모델의 겉면입니다. 겉면은 방향마다 타원체의 몇 배 거리인가(HEAD_CELLS 칸의 표)로 들고
// 있고, 뿌리의 자리·정지 자세·시뮬의 충돌·두피 칠이 모두 그것을 따릅니다. 스타일의 값(두피 끝, 묶음 자리, 길이)은 타원체 기준 그대로입니다.
//
// 좌표: 머리 중심이 원점, y 위, +z 얼굴 앞. 방향(단위 구)에 headRadii 를 곱하면 머리 타원체 위 점입니다. 길이 단위는 머리 반지름쯤이 1.
// 층: 가닥은 뿌리에서 멀리 온 만큼 머리에서 뜹니다(volume). 위에서 온 가닥이 늘 아래에서 난 가닥 위에 놓이므로 다발의 뿌리가 비늘처럼
// 드러나지 않습니다.
// 같은 옵션·씨앗이면 같은 결과입니다. 그래픽스에 기대지 않습니다. 빌드 옵션 YERM_HAIR(코드 정의 YR_HAIR, 기본 ON)를 끄면 없습니다.

#include "../core/yr_array.h"
#include "../math/yr_math.h"

#include <cstdint>

namespace yr {

    /// 묶음 하나: 어느 뿌리의 머리를 어디에 모으는가(정지 자세).
    struct HairTie {
        /// 묶는 뿌리: 방향(단위 구)이 두 반공간에 모두 드는 것 — dot(방향, xyz) > w. 여러 묶음에 들면 앞의 것.
        vec4 region[2] = { vec4(0.0f, 0.0f, 0.0f, -1.0f), vec4(0.0f, 0.0f, 0.0f, -1.0f) };
        /// 모이는 자리(머리 좌표). 머리 겉면에서 radius 만큼은 떠 있어야 하고, 그보다 낮으면 HairGroom::grow 가 그만큼 올려 적습니다.
        vec3 position = vec3(0.0f, 0.4f, -1.2f);
        /// 묶음을 지나는 머리의 방향(뒤쪽 끝으로, 0 이 아니면 됨).
        vec3 axis = vec3(0.0f, 0.0f, -1.0f);
        /// 묶인 머리의 굵기(반지름).
        float radius = 0.10f;
        /// 묶음을 나온 머리가 사방으로 퍼지는 정도(0 = 나란히).
        float spread = 0.6f;
    };

    /// 앞머리: 이마 위의 뿌리를 나머지와 섞지 않는 부위로 떼어, 길이·방향·다발 굵기를 따로 정합니다. 묶음보다 먼저라 묶이지 않습니다.
    struct HairBangs {
        bool enabled = true;
        /// 드는 뿌리: 방향(단위 구)의 z 가 이보다 크고 |x| 가 width 보다 작은 것.
        float start = 0.5f, width = 0.55f;
        /// 이마의 두피 끝에서부터의 길이(위에서 난 가닥은 거기까지 오는 만큼 더 길어 끝이 나란함).
        float length = 1.2f;
        /// 가르마 양옆으로 넘기는 정도: 0 = 곧장 앞으로 내림, 1 = 옆으로. 0.2 보다 작으면 가르마 없이 이어짐.
        float sweep = 0.75f;
        /// 기준 가닥·다발을 나머지보다 몇 배 촘촘히 심는가.
        float guideDetail = 3.0f, clumpDetail = 4.0f;
    };

    /// 다발 하나의 길이를 따로 정함. 다발은 번호가 아니라 뿌리의 방향으로 가리켜, 다시 뿌려도(두피 끝·묶음이 바뀌어도) 같은 다발에 걸립니다.
    struct HairCut {
        static constexpr float SHORTEST = 0.05f, LONGEST = 3.0f;
        /// 다발의 방향(단위 구). 같은 부위에서 가장 가까운 다발에 걸리고, 다발 사이의 간격보다 멀면 걸리지 않음(지워지지는 않음).
        vec3 direction = vec3(0.0f, 1.0f, 0.0f);
        /// 원래 길이의 배. 묶인 머리는 묶음 뒤의 꼬리만.
        float length = 1.0f;
    };

    /// 손으로 심은 다발 하나(HairGroom::plants). 자기 가닥만 가지므로 옆에 더 심거나 지워도 바뀌지 않습니다.
    struct HairPlant {
        static constexpr float SMALLEST = 0.02f, LARGEST = 1.0f;
        static constexpr uint32_t MAX_STRANDS = 4000;
        /// 늘어진 다발의 단면. 뿌리는 어느 쪽이든 두피 위의 둥근 구역.
        enum class Form : uint32_t {
            /// 두피를 따라 누운 그대로 — 넓은 쪽만 구역의 너비이고 얇은 띠.
            RIBBON,
            /// 뿌리에서 멀어지며 둥근 기둥으로. 흐르는 쪽의 위에서 난 가닥이 바깥에 놓임.
            ROUND,
        };
        /// 심은 자리의 방향(단위 구). 두피 밖이면 나지 않음(지워지지는 않음).
        vec3 direction = vec3(0.0f, 1.0f, 0.0f);
        /// 가닥이 나는 둥근 구역의 반지름(라디안).
        float radius = 0.15f;
        /// 구역에 고르게 심는 가닥 수. 구역이 두피 끝에 걸치면 그 밖의 것은 빠짐.
        uint32_t strands = 48;
        Form form = Form::RIBBON;
        /// 그 자리의 원래 길이의 배(HairCut 과 같은 범위). 묶인 머리는 묶음 뒤의 꼬리만.
        float length = 1.0f;
        /// 빗은 방향: direction 에서 두피를 따라 나아가는 쪽이고, 길이는 그쪽으로 누워 가다 늘어지기 시작하는 거리(단위 구, 라디안).
        /// FAINTEST 보다 짧으면 빗지 않은 것 — 그 자리의 방향대로. 묶이는 자리의 다발은 묶음으로 가므로 쓰지 않음.
        static constexpr float FAINTEST = 0.02f, FARTHEST = 3.0f;
        vec3 comb = vec3(0.0f, 0.0f, 0.0f);
    };

    /// 기준 가닥 하나: 뿌리에서 끝까지의 점. 간격은 고르되, 묶이면 묶음 앞과 뒤가 저마다 고름.
    struct HairGuide {
        static constexpr uint32_t SEGMENTS = 24;
        /// 뿌리의 방향(단위 구).
        vec3 direction;
        float length = 0.0f;
        /// 늘린 다발(HairCut)이 없을 때의 길이(묶이면 묶음 뒤의 것)와, 늘린 다발 때문에 그 몇 배로 길렀는가.
        float natural = 0.0f, longer = 1.0f;
        /// 부위(HairGroom::regionOf). 부위가 다르면 섞이지 않음.
        uint32_t region = 0;
        /// 빗은 다발의 것: 뿌리에서 laid 마디까지는 두피에 눕고 hung 마디부터는 늘어짐(시뮬에서 두피가 붙드는 정도가 1 → 0). 아니면 0.
        uint32_t laid = 0, hung = 0;
        vec3 points[SEGMENTS + 1];
        /// 점마다 들어가지 못하는 타원체의 비율(머리 타원체 = 1) — 멀리 온 점일수록 큼. 시뮬도 이 층을 지킴.
        float shell[SEGMENTS + 1] = {};
    };

    /// 가닥 또는 다발의 뿌리(48 바이트, 셰이더 hair_data.glsl 의 HairRoot 와 같은 배치).
    struct HairRoot {
        static constexpr uint32_t GUIDES = 6;
        /// 머리 타원체 위 자리.
        float x = 0.0f, y = 0.0f, z = 0.0f;
        /// [0, 1) 난수(길이·색 차이에 씀).
        float random = 0.0f;
        /// 섞을 기준 가닥 번호와 무게(65535 = 1, 합은 1 근처 — 셰이더가 합으로 나눔).
        uint16_t guide[GUIDES] = {};
        uint16_t weight[GUIDES] = {};
        /// 가닥: 다발 번호. 다발: 첫 가닥 번호.
        uint32_t first = 0;
        /// 가닥: 아래 8 비트 = 두피 끝에 가까운 정도 0 ~ 255(뿌리를 가늘게 시작함), 위 16 비트 = 기준 가닥의 어디까지 자라는가(65535 = 끝까지).
        /// 다발: 아래 16 비트 = 가닥 수, 위 8 비트 = 둥근 단면(HairPlant::Form::ROUND)이면 구역의 반지름 / LARGEST × 255(적어도 1), 아니면 0.
        uint32_t count : 24;
        /// 묶인 마디(0 = 안 묶임).
        uint32_t tieNode : 8;

        HairRoot() : count(0), tieNode(0) {}
    };
    static_assert(sizeof(HairRoot) == 48);

    /// 뿌린 다발 하나(고르고 고치는 도구용, HairGroom::clumps 와 같은 차례).
    struct HairClump {
        /// 뿌리의 방향(단위 구) — HairCut::direction 에 그대로.
        vec3 direction;
        uint32_t region = 0;
        /// 걸린 HairCut 의 길이(없으면 1).
        float length = 1.0f;
        /// 심은 것의 단면(뿌린 다발은 늘 RIBBON).
        HairPlant::Form form = HairPlant::Form::RIBBON;
        /// 곡선(HairBatch::readClumps)의 어디까지가 이 다발인가, 마디 번호 0 ~ SEGMENTS.
        float end = 0.0f;
    };

    /// 기준 가닥 기르기.
    struct HairGrowOptions {
        /// 온 구에 심었을 때의 수. 두피에 드는 것만 남습니다(170 이면 93 쯤).
        uint32_t guideDensity = 170;
        float length = 2.5f;
        /// 이마 쪽(앞머리 자리) 길이.
        float frontLength = 1.0f;
        /// 길이 1 마다 아래로 굽는 세기.
        float gravity = 5.5f;
        /// 뿌리에서 서는 정도(머리 바깥 방향). 크면 아래 뿌리의 가닥이 위에서 온 가닥을 뚫고 나와 비늘처럼 보입니다.
        float lift = 0.0f;
        /// 멀리 온 가닥이 머리에서 뜨는 높이(반지름 비).
        float volume = 0.18f;
    };

    /// 가닥·다발 뿌리기. 수는 모두 두피에 드는 수가 아니라 온 구에 뿌렸을 때의 수입니다(두피는 절반쯤).
    struct HairScatterOptions {
        uint32_t strandDensity = 9000;
        uint32_t clumpDensity = 190;
        uint64_t seed = 3;
    };

    class HairGroom {
    public:
        static constexpr uint32_t HAIRLINE_KNOTS = 8;
        /// 배열 번호가 16 비트라서의 상한.
        static constexpr uint32_t MAX_GUIDES = 65535;
        static constexpr uint32_t MAX_TIES = 8;
        /// 묶음이 잇는 마디. 섞는 기준 가닥들이 같은 번째에서 만나야 하므로 모두 같음.
        static constexpr uint32_t TIE_NODE = 8;

        /// 머리 타원체 반지름.
        vec3 headRadii = vec3(0.88f, 1.05f, 1.0f);
        /// 머리의 겉면을 모델에서 잽니다(머리 좌표, headRadii 를 먼저). 한가운데(원점)에서 뻗어 처음 만나는 면이고, 목처럼 타원체의 MAX_RATIO 배
        /// 안에 면이 없는 쪽은 타원체 그대로입니다. 인덱스가 3 의 배수가 아니거나 정점을 벗어나면 알리고 false, 앞의 것 그대로. grow 를 다시 불러야 합니다.
        bool setHeadMesh(const vec3* points, uint32_t pointCount, const uint32_t* indices, uint32_t indexCount);
        /// 타원체로 되돌립니다.
        void clearHeadMesh() { headNodes.clear(); }
        static constexpr float MAX_RATIO = 1.25f;
        /// 겉면 표의 한 변(팔면체로 편 정사각형, 칸마다 네 귀를 이어 섞음 — hair_data.glsl 의 headAt 과 같은 식).
        static constexpr uint32_t HEAD_CELLS = 32;
        /// 표의 귀 (x, y) 의 값, 0 ~ HEAD_CELLS.
        float headNode(uint32_t x, uint32_t y) const { return headNodes.empty() ? 1.0f : headNodes[y * (HEAD_CELLS + 1) + x]; }
        /// 방향 d(길이는 상관없음)로 겉면이 타원체의 몇 배 거리인가.
        float headRatio(const vec3& d) const;
        /// 점 p 가 머리 한가운데에서 겉면까지의 몇 배 거리인가(1 보다 작으면 머릿속).
        float headDepth(const vec3& p) const;

        /// 두피의 아래 끝: 수평 방위의 z 성분(-1 뒤 ~ 1 앞)을 고르게 나눈 여덟 자리에서, 방향의 y 가 이 값보다 크면 두피. 사이는 그 점들을 지나는 곡선.
        float hairline[HAIRLINE_KNOTS] = { -0.42f, -0.31f, -0.21f, -0.10f, -0.02f, 0.16f, 0.52f, 0.62f };

        /// 방향의 y 가 두피 끝보다 얼마나 위인가(양수면 두피).
        float scalpHeight(const vec3& direction) const;

        /// 앞머리의 부위 번호. 1 ~ MAX_TIES 는 묶음 번호 + 1, 0 은 나머지.
        static constexpr uint32_t BANGS = MAX_TIES + 1;

        /// 묶음들·앞머리·가르마(앞쪽 두피를 나누는 방향의 x). grow 전에 채웁니다.
        Array<HairTie> ties;
        HairBangs bangs;
        float part = 0.0f;
        /// 길이를 따로 정한 다발들. 줄이기만 했으면 scatter 만, 1 보다 늘린 것이 있으면(바뀌면) grow 부터 — 그 다발의 기준 가닥을 길게 기르고 이웃은 제 길이까지만 씁니다.
        Array<HairCut> cuts;
        /// 참이면 머리카락은 plants 에서만 남(scatter 대신 plant — HairStyleAsset::build 가 고름). cuts 는 쓰지 않음.
        bool planted = false;
        Array<HairPlant> plants;
        /// 방향 d 의 뿌리가 드는 부위.
        uint32_t regionOf(const vec3& direction) const;
        /// 두 뿌리가 가르마를 사이에 두고 갈라져 있는가(둘 다 region 에 듦).
        bool parted(const vec3& a, const vec3& b, uint32_t region) const;

        /// 묶인 가닥은 묶음에 닿고 조금 남을 만큼은 길어집니다(짧은 머리는 묶이지 않으므로). 기준 가닥을 새로 기릅니다(뿌린 가닥·다발은 비움). 두피에 심긴 것이 없거나 옵션이 틀리면 알리고 false, 앞 내용은 그대로.
        bool grow(const HairGrowOptions& options);
        /// 가닥·다발을 새로 뿌립니다. 기준 가닥이 없거나 두피에 든 가닥·다발이 없으면 알리고 false, 앞 내용은 그대로.
        bool scatter(const HairScatterOptions& options);
        /// scatter 의 다른 갈래: plants 만으로 다발·가닥을 심습니다. 하나도 없으면 두피뿐인 머리(가닥·다발이 빈 채로 참).
        /// 1 보다 늘렸거나 빗은 것이 있으면(바뀌면) grow 부터 — 빗은 다발은 자기 기준 가닥을 하나씩 가짐. 기준 가닥이 없거나 값이 틀리면 알리고 false, 앞 내용은 그대로.
        bool plant(uint64_t seed);

        /// 함께 쓰는 기준 가닥, 그 뒤로 빗은 다발의 것(심은 차례).
        const Array<HairGuide>& guides() const noexcept { return guideList; }
        /// 가닥 뿌리, 다발 차례.
        const Array<HairRoot>& strands() const noexcept { return strandList; }
        const Array<HairRoot>& clumps() const noexcept { return clumpList; }
        const Array<HairClump>& clumpPlaces() const noexcept { return placeList; }

    private:
        Array<float> headNodes;   // (HEAD_CELLS + 1)², 비면 타원체
        Array<HairGuide> guideList;
        uint32_t sharedGuides = 0;   // guideList 가운데 함께 쓰는 것의 수
        Array<HairRoot> strandList;
        Array<HairRoot> clumpList;
        Array<HairClump> placeList;
    };
}

#endif
