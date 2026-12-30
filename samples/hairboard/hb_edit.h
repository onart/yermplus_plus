#ifndef HB_EDIT_H_
#define HB_EDIT_H_

// 스타일 저작(spec-33 C1·C2): 화면에서 끌어 고치는 손잡이. 묶음의 자리·방향·범위, 가르마, 두피 끝선을 머리 위의 점으로 보이고, 끈 만큼 StyleParts 를 바꿉니다.
// 다발 모드는 화면의 머리카락을 눌러(pick) 다발을 고르고, 고른 다발의 끝을 끌어 길이를 바꿉니다. 고른 다발은 번호가 아니라 방향으로 기억합니다(다시 뿌려도 남게).
// 심기 모드(spec-33 C3)는 빈 두피에서 시작한 스타일(StyleParts::planted)에서 두피를 누른 자리에 다발을 하나씩 심습니다.
// 빗기 모드(spec-33 C6)는 심은 다발을 잡아 끌어, 뿌리에서 커서 쪽으로 눕힙니다(HairPlant::comb).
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
        Array<HairCut> cuts;
        bool planted = false;
        Array<HairPlant> plants;
    };

    enum class EditMode : uint32_t { NONE, TIES, PART, HAIRLINE, CLUMPS, PLANT, COMB };

    class StyleEditor {
    public:
        static constexpr uint32_t NONE = 0xFFFFFFFFu;

        /// 이번 프레임의 보기와 머리의 자리(가리키는 것은 부른 쪽이 가짐). width·height 는 창(픽셀).
        const HairView* view = nullptr;
        const HairGroom* groom = nullptr;
        vec3 headPosition;
        quat headRotation;
        float width = 0.0f, height = 0.0f;
        /// 손잡이의 크기와 잡히는 거리의 배율(손가락이면 크게).
        float scale = 1.0f;
        /// 지금 보이는 다발의 곡선(HairBatch::readClumps 가 준 것)과 그 다발 수. groom 의 것과 수가 다르면 쓰지 않음.
        const vec4* curves = nullptr;
        uint32_t curveClumps = 0;

        EditMode mode = EditMode::NONE;
        /// 커서(밑의 다발을 미리 보임).
        vec2 hover = vec2(-1.0e6f, -1.0e6f);
        /// 고른 묶음.
        uint32_t tie = 0;
        /// 좌우로 마주 보는 묶음을 함께 고침. 한가운데의 묶음은 가운데에 둠.
        bool mirror = true;

        /// cursor 밑의 손잡이를 잡음(묶음이면 고름). 빗기 모드에서는 다발을 고르며 잡음 — add 면 고른 것에 더함. 없으면 false.
        bool press(const vec2& cursor, const StyleParts& parts, bool add);
        /// 잡은 것을 옮김. 값이 바뀌었으면 true.
        bool drag(const vec2& cursor, StyleParts* parts);
        void release() { held = Kind::NONE; }

        /// cursor 밑의 다발을 고름(CLUMPS 모드). add 면 고른 것에 더하거나 뺌. 머리카락이 없으면 고른 것을 비움.
        void pick(const vec2& cursor, bool add);
        /// 고른 다발(과 mirror 면 마주 보는 다발)의 길이를 length 배로. 바뀌었으면 true.
        bool setLength(StyleParts* parts, float length);
        /// 고른 첫 다발의 길이. 고른 것이 없으면 0.
        float pickedLength() const;
        uint32_t pickedCount() const { return uint32_t(picked.size()); }
        /// 불러오거나 되돌린 뒤처럼 고른 것을 버릴 때.
        void clearPicked() { picked.clear(); }
        /// 고른 다발(과 mirror 면 맞은편)의 단면을(planted 만). 바뀌었으면 true.
        bool setForm(StyleParts* parts, HairPlant::Form form);
        /// 고른 다발(과 mirror 면 맞은편)의 빗은 것을 품. 바뀌었으면 true.
        bool clearComb(StyleParts* parts) const;
        /// 고른 첫 다발의 단면. 고른 것이 없으면 다음에 심을 것의.
        HairPlant::Form shownForm() const;
        /// 고른 다발(과 mirror 면 맞은편)을 없앰(planted 만). 없앤 수.
        uint32_t removePicked(StyleParts* parts);

        /// 다음에 심을 다발의 값(direction 은 안 씀).
        HairPlant brush;
        enum class Planting : uint32_t { MISSED, WAITING, PLANTED, FULL };
        /// cursor 밑의 두피에 심음(mirror 면 맞은편에도). begin 이면 새 획의 처음, 아니면 앞에 심은 것에서 구역만큼 떨어졌을 때만(WAITING).
        /// 두피가 아니면 MISSED, 더 심을 수 없으면 FULL.
        Planting plant(const vec2& cursor, StyleParts* parts, bool begin);
        bool dragging() const { return held != Kind::NONE; }
        void draw(ui::DrawList* list, const StyleParts& parts) const;
        /// 이름의 손잡이가 보이는 자리(tie·axis·cap·rim·part·line0 ~ line7·tip). 시험용.
        bool find(const char* name, const StyleParts& parts, vec2* out) const;

        /// 묶음 i 와 좌우로 마주 보는 묶음(없으면 NONE).
        static uint32_t partnerOf(const StyleParts& parts, uint32_t i);
        /// 묶음 from 의 좌우를 바꿔 to 에.
        static void copyMirrored(StyleParts* parts, uint32_t from, uint32_t to);

    private:
        enum class Kind : uint32_t { NONE, TIE, AXIS, CAP, RIM, PART, LINE, TIP, COMB };
        struct Handle {
            Kind kind = Kind::NONE;
            uint32_t index = 0;
            vec3 at;              // 머리 좌표
            bool onHead = false;  // 머리 겉면 위(뒤쪽이면 흐리게)
        };
        static constexpr uint32_t MAX_TIPS = 32;
        static constexpr uint32_t MAX_HANDLES = 2 * HairGroom::HAIRLINE_KNOTS + HairGroom::MAX_TIES + 3 + MAX_TIPS;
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
        vec3 directionAt(const vec2& cursor, bool* hit = nullptr) const;
        /// 다발 곡선이 지금 머리 모양의 것인가.
        bool curvesReady() const { return groom && curves && curveClumps > 0 && curveClumps == groom->clumpPlaces().size(); }
        /// 다발 i 의 곡선에서 마디 t(소수) 자리.
        vec3 curveAt(uint32_t i, float t) const;
        /// cursor 밑에서 가장 앞의 다발(없으면 NONE).
        uint32_t clumpUnder(const vec2& cursor) const;
        /// 방향이 d 인 다발(없으면 NONE)과, 그 좌우 맞은편에서 가장 가까운 다발(한가운데거나 멀면 NONE).
        uint32_t clumpOf(const vec3& d) const;
        uint32_t oppositeOf(uint32_t clump) const;
        /// 길이를 바꿀 다발들: 고른 것과 그 맞은편, 겹치지 않게.
        void targets(Array<uint32_t>* out) const;
        bool cut(StyleParts* parts, uint32_t clump, float length) const;
        void drawClump(ui::DrawList* list, uint32_t clump, float radius, uint32_t color) const;
        void dot(ui::DrawList* list, const vec3& p, float radius, uint32_t color, bool onHead) const;

        /// 방향이 d 인 심은 다발(없으면 NONE).
        static uint32_t plantOf(const StyleParts& parts, const vec3& d);

        Kind held = Kind::NONE;
        uint32_t heldIndex = 0, heldPartner = NONE;
        float heldDepth = 0.0f;
        float heldRise = 1.0f;   // 잡은 묶음이 머리 한가운데에서 겉면까지의 몇 배 거리인가
        bool heldFar = false;    // 잡은 묶음이 머리 너머에 있음
        vec2 heldOffset;      // 손잡이 가운데 - 커서
        vec2 heldFrom;        // 다발을 잡은 자리(조금 움직일 때까지는 빗지 않음)
        bool combing = false;
        vec3 lastPlant;       // 이 획에서 마지막으로 심은 자리
        Array<vec3> picked;                 // 고른 다발의 방향
        // 다발의 끝을 잡은 동안: 그때의 곡선(머리 좌표, 끝 너머는 곧게 이은 것)과 거기까지의 길이, 그때의 다발들과 길이.
        Array<vec3> heldCurve;
        Array<float> heldAlong;
        float heldEnd = 0.0f, heldLength = 1.0f;
        Array<vec3> heldTargets;
        Array<float> heldLengths;
    };
}

#endif
