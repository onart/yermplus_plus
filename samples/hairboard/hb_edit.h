#ifndef HB_EDIT_H_
#define HB_EDIT_H_

// 스타일 저작(spec-33 C1): 화면에서 끌어 고치는 손잡이. 묶음의 자리·방향·범위, 가르마, 두피 끝선을 머리 위의 점으로 보이고, 끈 만큼 StyleParts 를 바꿉니다.
// 손잡이의 자리는 늘 값에서 바로 나오므로 되돌리기·불러오기 뒤에 맞출 것이 없습니다. 기르기는 부른 쪽이 합니다.

#include "../../src/core/yr_array.h"
#include "../../src/math/yr_math.h"
#include "../../src/physvis/yr_hair_batch.h"
#include "../../src/physvis/yr_hair_groom.h"
#include "../../src/ui/yr_ui_draw_list.h"

#include <cstdint>

namespace yr::hb {

    /// 손잡이로 고치는 값(HairGroom 의 입력 가운데).
    struct StyleParts {
        Array<HairTie> ties;
        HairBangs bangs;
        float part = 0.0f;
        float hairline[HairGroom::HAIRLINE_KNOTS] = {};
    };

    enum class EditMode : uint32_t { NONE, TIES, PART, HAIRLINE };

    class StyleEditor {
    public:
        static constexpr uint32_t NONE = 0xFFFFFFFFu;

        /// 이번 프레임의 보기와 머리의 자리(가리키는 것은 부른 쪽이 가짐). width·height 는 창(픽셀).
        const HairView* view = nullptr;
        const HairGroom* groom = nullptr;
        vec3 headPosition;
        quat headRotation;
        float width = 0.0f, height = 0.0f;

        EditMode mode = EditMode::NONE;
        /// 고른 묶음.
        uint32_t tie = 0;
        /// 좌우로 마주 보는 묶음을 함께 고침. 한가운데의 묶음은 가운데에 둠.
        bool mirror = true;

        /// cursor 밑의 손잡이를 잡음(묶음이면 고름). 없으면 false.
        bool press(const vec2& cursor, const StyleParts& parts);
        /// 잡은 것을 옮김. 값이 바뀌었으면 true.
        bool drag(const vec2& cursor, StyleParts* parts);
        void release() { held = Kind::NONE; }
        bool dragging() const { return held != Kind::NONE; }
        void draw(ui::DrawList* list, const StyleParts& parts) const;
        /// 이름의 손잡이가 보이는 자리(tie·axis·cap·rim·part·line0 ~ line7). 시험용.
        bool find(const char* name, const StyleParts& parts, vec2* out) const;

        /// 묶음 i 와 좌우로 마주 보는 묶음(없으면 NONE).
        static uint32_t partnerOf(const StyleParts& parts, uint32_t i);
        /// 묶음 from 의 좌우를 바꿔 to 에.
        static void copyMirrored(StyleParts* parts, uint32_t from, uint32_t to);

    private:
        enum class Kind : uint32_t { NONE, TIE, AXIS, CAP, RIM, PART, LINE };
        struct Handle {
            Kind kind = Kind::NONE;
            uint32_t index = 0;
            vec3 at;              // 머리 좌표
            bool onHead = false;  // 머리 겉면 위(뒤쪽이면 흐리게)
        };
        static constexpr uint32_t MAX_HANDLES = 2 * HairGroom::HAIRLINE_KNOTS + HairGroom::MAX_TIES + 3;
        static constexpr float AXIS_LENGTH = 0.45f;

        /// 지금 모드의 손잡이들. 수를 돌려줌.
        uint32_t handles(const StyleParts& parts, Handle* out) const;
        /// 머리 좌표의 점 → 창의 픽셀. 눈 뒤면 false.
        bool project(const vec3& p, vec2* out, float* depth) const;
        /// 머리 겉면의 점이 눈을 등졌는가.
        bool facesAway(const vec3& p) const;
        /// 방향(단위 구) → 머리 겉면의 점.
        vec3 onSurface(const vec3& direction) const;
        /// cursor 에서 본 머리 겉면의 방향(단위 구). 비껴가면 가장 가까운 쪽.
        vec3 directionAt(const vec2& cursor) const;
        void dot(ui::DrawList* list, const vec3& p, float radius, uint32_t color, bool onHead) const;

        Kind held = Kind::NONE;
        uint32_t heldIndex = 0, heldPartner = NONE;
        float heldDepth = 0.0f;
        vec2 heldOffset;      // 손잡이 가운데 - 커서
    };
}

#endif
