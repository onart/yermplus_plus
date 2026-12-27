#ifndef YR_HAIR_GROOM_H_
#define YR_HAIR_GROOM_H_

// 머리 모양(spec-33 H1, STRUCTURE 노드 HAIR_GROOM): 적은 기준 가닥(HairGuide)과, 두피 전체에 뿌린 가닥·다발의 뿌리(HairRoot)입니다.
// 가닥 점은 여기 없습니다 — GPU 가 기준 가닥을 섞어 만듭니다(HairStrandRenderer).
//
//   grow      머리 타원체의 두피 영역에 기준 가닥을 고르게 심고 기본 모양(앞 가르마·아래로 떨어지는 머리)으로 기릅니다. 정지 자세 하나.
//   scatter   가닥·다발의 뿌리를 뿌리고, 뿌리마다 가까운 기준 가닥 여섯과 무게, 가닥마다 다발을 정합니다. 기준 가닥 뒤에 부릅니다.
//             가닥은 다발 차례로 늘어놓아 다발 하나의 가닥이 이어진 구간입니다(first·count).
//
// 좌표: 머리 중심이 원점, y 위, +z 얼굴 앞. 방향(단위 구)에 headRadii 를 곱하면 머리 타원체 위 점입니다. 길이 단위는 머리 반지름쯤이 1.
// 층: 가닥은 뿌리에서 멀리 온 만큼 머리에서 뜹니다(volume). 위에서 온 가닥이 늘 아래에서 난 가닥 위에 놓이므로 다발의 뿌리가 비늘처럼
// 드러나지 않습니다.
// 같은 옵션·씨앗이면 같은 결과입니다. 그래픽스에 기대지 않습니다.

#include "../core/yr_array.h"
#include "../math/yr_math.h"

#include <cstdint>

namespace yr {

    /// 기준 가닥 하나: 뿌리에서 끝까지 같은 간격의 점.
    struct HairGuide {
        static constexpr uint32_t SEGMENTS = 40;
        /// 뿌리의 방향(단위 구).
        vec3 direction;
        float length = 0.0f;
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
        /// 가닥: 0. 다발: 가닥 수.
        uint32_t count = 0;
    };
    static_assert(sizeof(HairRoot) == 48);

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

        /// 머리 타원체 반지름.
        vec3 headRadii = vec3(0.88f, 1.05f, 1.0f);
        /// 두피의 아래 끝: 수평 방위의 z 성분(-1 뒤 ~ 1 앞)을 고르게 나눈 여덟 자리에서, 방향의 y 가 이 값보다 크면 두피. 사이는 직선으로 섞음.
        float hairline[HAIRLINE_KNOTS] = { -0.42f, -0.31f, -0.21f, -0.10f, -0.02f, 0.16f, 0.52f, 0.62f };

        /// 방향의 y 가 두피 끝보다 얼마나 위인가(양수면 두피).
        float scalpHeight(const vec3& direction) const;

        /// 기준 가닥을 새로 기릅니다(뿌린 가닥·다발은 비움). 두피에 심긴 것이 없거나 옵션이 틀리면 알리고 false, 앞 내용은 그대로.
        bool grow(const HairGrowOptions& options);
        /// 가닥·다발을 새로 뿌립니다. 기준 가닥이 없거나 두피에 든 가닥·다발이 없으면 알리고 false, 앞 내용은 그대로.
        bool scatter(const HairScatterOptions& options);

        const Array<HairGuide>& guides() const noexcept { return guideList; }
        /// 가닥 뿌리, 다발 차례.
        const Array<HairRoot>& strands() const noexcept { return strandList; }
        const Array<HairRoot>& clumps() const noexcept { return clumpList; }

    private:
        Array<HairGuide> guideList;
        Array<HairRoot> strandList;
        Array<HairRoot> clumpList;
    };
}

#endif
