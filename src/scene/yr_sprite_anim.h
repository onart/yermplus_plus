#ifndef YR_SPRITE_ANIM_H_
#define YR_SPRITE_ANIM_H_

// 2D 컷 애니메이션(spec-31 OS1c, 자원 3차): 시트(yr_sprite_sheet.h)의 스프라이트를 머무는 시간과 함께 늘어놓은 클립 여럿.
// 애셋은 SPRITE_ANIM(JSON 텍스트를 팩에 그대로, 런타임에 읽음).
//
//   {
//     "sheet": "sprites/hero.sheet",                           // 기본 시트
//     "clips": [
//       { "name": "run", "loop": "repeat",                     // repeat(기본) | once | pingpong
//         "cuts": [ { "sprite": "run0", "ms": 100 },
//                   { "sprite": "run1", "ms": 80, "sheet": "sprites/fx.sheet" } ],   // 컷마다 다른 시트도 됨(선택)
//         "tags": [ { "name": "step", "cut": 1 } ] }          // 태그 → 컷 번호(클립 안). 컷에 칸을 두지 않음
//     ]
//   }
//
//   의존    시트(SPRITE_SHEET): 0 번이 기본 시트, 그 뒤 컷이 쓰는 다른 시트(나온 순서, 겹치지 않음). 묶을 때 스프라이트 이름을 번호로 바꿉니다.
//   시간    머무는 시간은 ms(유한한 양수)로 적고 ns 정수로 둡니다(반올림, 최소 1 ns). 애니메이터의 시간도 ns 정수라 결정적입니다.
//
// 애니메이터(SpriteAnimator, 아래층): 받은 dt 로 컷을 고르는 상태 기계입니다. 사건은 힙 없이 각자 폴링합니다(축 5) — 받는 쪽이 자기
// update 에서 상태 질의 칸(지금 클립·컷·끝남·이번 갱신에 들어간 컷·태그)을 묻습니다.
//   들어간 컷   update(또는 play) 한 번 동안 새로 들어간 컷을 순서대로 빠짐없이 듭니다(dt 가 커서 여럿을 넘어도). 다만 반복·왕복 클립에서
//               dt 가 한 바퀴의 두 배를 넘으면 가운데 온 바퀴는 접고 그 수를 skippedLoops() 로 줍니다(한 tick 에 끝없이 쌓이지 않게).
//   태그        들어간 컷에 걸린 태그(클립 태그 목록 순서)를 같은 규칙으로.
//   once        마지막 컷의 시간이 다 지나면 finished() 가 켜지고 마지막 컷에 머뭅니다.
//   pingpong    0 → n−1 → 1 → 0 … (양 끝 컷은 한 번씩).
//
// 컴포넌트(SpriteAnimRenderer, 윗단): 항목 + 스프라이트 묶음(스프라이트 하나) + 애니메이터 + 시트마다의 SpriteMaterial 을 듭니다.
// 컷이 바뀌면 묶음을 다시 쓰고, 시트가 바뀌면 항목의 머티리얼 포인터만 갈아 끼웁니다(머티리얼은 setAnimation 때 시트마다 만들어 둠).
// 컴포넌트로는 Manager<SpriteAnimRenderer, 0, 0, Reap::MarkOnly>(프레임마다 update 가 dt(ns)를 줌), 엔티티 없이 쓰면 앱이 tick(dt) 을 부릅니다.
// 구현은 yr_sprite_anim_renderer.cpp(그래픽스를 부르는 쪽을 떼어, 파싱·애니메이터를 단위 시험이 GPU 없이 링크하게).
//
// 묶음(SpriteAnimGroup<C>, 윗단): 같은 시트(텍스처) 하나만 쓰는 렌더러 여럿을 명시적으로 넣어(join) 항목 하나·그리기 한 번으로 그립니다
// (엔진이 알아서 합치지 않음 — 넣는 것은 윗단). 넣은 렌더러는 자기 항목을 그리지 않고(머티리얼을 비움), 묶음이 refresh 때 넣은 순서대로
// 지금 컷을 모읍니다. 정렬은 묶음 항목의 한 자리이고 묶음 안은 넣은 순서입니다(축 6).
//   자리    렌더러마다 Transform<2, C> 를 함께 줍니다(같은 묶음은 커버리지 C 하나로 통일 — 분기 없이 전역 위치·회전·스케일을 읽음).
//           전단이 생기는 커버리지(ROTATE_SCALE·AFFINE)는 Sprite 로 담을 수 없어 받지 않습니다(static_assert). 묶음 항목의 자리는
//           Transform 을 붙이지 않은 항등(월드)으로 두십시오 — 스프라이트가 그 Transform 들의 전역 좌표에 놓입니다.
//   거절    애니메이션이 묶음 시트 하나만 쓰지 않으면(컷마다 다른 시트) join 이 거절합니다. 이미 다른 묶음에 든 렌더러도.
//   수명    렌더러가 소멸하면 스스로 빠지고, 묶음이 소멸하면 넣은 렌더러를 모두 풀어 줍니다(다시 자기 항목으로 그림). Transform 은
//           넣어 둔 동안 살아 있어야 합니다(감지하지 않음).
//   갱신    컴포넌트로는 Manager<SpriteAnimGroup<C>, 0, 1, Reap::MarkOnly> 처럼 렌더러(우선순위 0)보다 뒤에 돌게 두십시오. 엔티티 없이
//           쓰면 렌더러를 진행한 뒤 refresh 를 부릅니다.
//
// 실패의 세부 값: 낮은 8 비트가 Result, 그 위가 JSON 문법 오류의 줄(1 부터, 그 밖은 0).

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include "../core/yr_array.h"
#include "../core/yr_asset_manager.h"
#include "../core/yr_hash_map.h"
#include "../core/yr_log.h"
#include "../core/yr_string.h"
#include "../core/yr_unique_ptr.h"
#include "yr_sprite_sheet.h"

namespace yr {
    class Entity;
    class SpriteAnimRenderer;

    namespace detail {
        /// SpriteAnimGroup<C> 의 커버리지와 무관한 기반(렌더러가 소멸할 때 빠지는 길).
        class SpriteAnimGroupBase {
        public:
            /// r 을 목록에서 뺍니다(r 의 상태는 건드리지 않음 — 소멸 중).
            virtual void drop(SpriteAnimRenderer* r) noexcept = 0;
        protected:
            ~SpriteAnimGroupBase() = default;
        };
    }

    /// 클립의 반복 방식.
    enum class SpriteLoop : uint8_t {
        REPEAT,
        ONCE,
        PINGPONG,
    };

    /// 컷 하나(묶인 뒤: 시트 번호 = SpriteAnimation::sheet 번호, 스프라이트 번호 = 그 시트 안).
    struct SpriteCut {
        uint32_t sheet = 0;
        uint32_t sprite = 0;
        uint64_t durationNs = 0;
    };

    /// 태그 하나(클립 안의 컷 번호에 걸림).
    struct SpriteTag {
        String name;
        uint32_t cut = 0;
    };

    /// 클립 하나. 컷·태그는 SpriteAnimation::cuts()·tags() 의 [first, first + count).
    struct SpriteClip {
        String name;
        SpriteLoop loop = SpriteLoop::REPEAT;
        uint32_t firstCut = 0, cutCount = 0;
        uint32_t firstTag = 0, tagCount = 0;
        /// 컷 시간의 합(왕복은 한 방향).
        uint64_t durationNs = 0;
    };

    class SpriteAnimation {
    public:
        enum class Result : uint32_t {
            OK,
            /// JSON 문법 오류.
            JSON,
            /// 최상위가 객체가 아니거나 모르는 칸이 있음.
            NOT_OBJECT,
            /// sheet 가 없거나 빈 글.
            NO_SHEET,
            /// clips 가 없거나 빈 배열이 아닌 배열이 아님.
            NO_CLIPS,
            /// 클립의 name 이 없거나 빔, loop 를 모름, cuts 가 빈 배열이거나 배열이 아님, 모르는 칸.
            BAD_CLIP,
            /// 같은 이름의 클립이 둘.
            DUPLICATE_CLIP,
            /// 컷의 sprite 가 없거나 빔, ms 가 유한한 양수가 아님, sheet 가 글이 아님, 모르는 칸.
            BAD_CUT,
            /// 태그의 name 이 없거나 빔, cut 이 클립 컷 범위 밖, 모르는 칸.
            BAD_TAG,
            /// 묶을 때: 시트가 없음.
            SHEET,
            /// 묶을 때: 시트에 그 이름의 스프라이트가 없음.
            SPRITE,
        };

        static constexpr uint32_t NONE = ~0u;

        SpriteAnimation() = default;
        SpriteAnimation(SpriteAnimation&&) noexcept = default;
        SpriteAnimation& operator=(SpriteAnimation&&) noexcept = default;
        SpriteAnimation(const SpriteAnimation&) = delete;
        SpriteAnimation& operator=(const SpriteAnimation&) = delete;

        /// 읽습니다. 실패하면 out 을 비우고 line 이 있으면 JSON 문법 오류의 줄을 넣습니다(그 밖은 0).
        static Result parse(const char* text, size_t size, SpriteAnimation* out, uint32_t* line);
        /// 의존(시트들, 0 번이 기본).
        void dependencies(Array<AssetId>* out) const;
        /// sheets[i] 가 sheetPath(i) 의 시트일 때 스프라이트 이름을 번호로 바꿉니다(관리자 스레드, 로더 create 가 부름). count 는 sheetCount().
        Result attachSheets(const SpriteSheet* const* sheets, uint32_t count);

        uint32_t sheetCount() const noexcept { return uint32_t(sheetPaths_.size()); }
        const String& sheetPath(uint32_t i) const { return sheetPaths_[i]; }
        /// 묶인 시트. 묶기 전·범위 밖은 nullptr.
        const SpriteSheet* sheet(uint32_t i) const noexcept { return i < sheets_.size() ? sheets_[i] : nullptr; }
        /// 이름으로 클립 번호. 없으면 NONE.
        uint32_t findClip(StringView name) const;
        const Array<SpriteClip>& clips() const noexcept { return clips_; }
        const Array<SpriteCut>& cuts() const noexcept { return cuts_; }
        const Array<SpriteTag>& tags() const noexcept { return tags_; }

        /// 의존 핸들(시트를 살려 둠, 로더가 채움).
        Array<UniquePtr<detail::ErasedRef>> sheetRefs;

    private:
        Array<String> sheetPaths_;
        Array<const SpriteSheet*> sheets_;
        Array<SpriteClip> clips_;
        Array<SpriteCut> cuts_;
        Array<String> cutSprites_;   // 묶기 전 컷의 스프라이트 이름(묶으면 비움)
        Array<SpriteTag> tags_;
        HashMap<String, uint32_t> clipNames_;
    };

    template<> struct AssetLoader<SpriteAnimation> {
        static constexpr AssetType TYPE = AssetType::SPRITE_ANIM;
        static constexpr bool HAS_DEPENDENCIES = true;
        using Staged = SpriteAnimation;
        static bool dependencies(const Array<uint8_t>& bytes, Array<AssetId>* out, uint32_t* detail) {
            SpriteAnimation a;
            uint32_t line = 0;
            const SpriteAnimation::Result r = SpriteAnimation::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), &a, &line);
            *detail = uint32_t(r) | (line << 8);
            if (r != SpriteAnimation::Result::OK) { return false; }
            a.dependencies(out);
            return true;
        }
        static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            uint32_t line = 0;
            const SpriteAnimation::Result r = SpriteAnimation::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), out, &line);
            *detail = uint32_t(r) | (line << 8);
            return r == SpriteAnimation::Result::OK;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>& deps, SpriteAnimation* out, uint32_t* detail) {
            *out = std::move(staged);
            Array<const SpriteSheet*> sheets;
            for (size_t i = 0; i < deps.size(); ++i) {
                auto s = deps.template get<SpriteSheet>(i);
                sheets.pushBack(s.get());
                if (s.get()) { out->sheetRefs.pushBack(UniquePtr<detail::ErasedRef>(new detail::RefHolder<SpriteSheet, MT>(std::move(s)))); }
            }
            const SpriteAnimation::Result r = out->attachSheets(sheets.data(), uint32_t(sheets.size()));
            *detail = uint32_t(r);
            return r == SpriteAnimation::Result::OK;
        }
    };

    /// 컷 애니메이션 재생기(아래층). 애니메이션은 이 재생기가 쓰는 동안 살아 있어야 합니다(감지하지 않음). 복사 가능. tick 스레드 전용.
    class SpriteAnimator {
    public:
        static constexpr uint32_t NONE = ~0u;

        /// 애니메이션을 바꿉니다(멈춤, 클립 없음).
        void setAnimation(const SpriteAnimation* animation);
        const SpriteAnimation* animation() const noexcept { return anim; }

        /// 클립을 처음부터(restart false 고 이미 그 클립을 재생 중이면 그대로) 재생합니다. 첫 컷이 들어간 컷·태그로 잡힙니다
        /// (이전 질의 칸은 지움). 없는 클립·애니메이션 없음은 false(그대로).
        bool play(uint32_t clip, bool restart = true);
        bool play(StringView clipName, bool restart = true);
        /// 멈춥니다(지금 컷에 머묾, update 가 시간을 쓰지 않음). 다시 resume.
        void pause() noexcept { paused = true; }
        void resume() noexcept { paused = false; }
        /// 재생 속도(0 이상, 유한). 기본 1. 그 밖은 무시.
        void setSpeed(float s) noexcept;
        float speed() const noexcept { return speedScale; }

        /// dt(ns)만큼 진행합니다. 질의 칸(들어간 컷·태그·접은 바퀴)은 매번 새로 씁니다.
        void update(uint64_t dtNs);

        // ---- 상태 질의(축 5) ----
        /// 지금 클립(없으면 NONE).
        uint32_t clip() const noexcept { return clipIndex; }
        /// 지금 컷(클립 안 번호, 없으면 NONE).
        uint32_t cut() const noexcept;
        /// 지금 컷(애니메이션 cuts() 의 것). 없으면 nullptr.
        const SpriteCut* currentCut() const noexcept;
        /// once 클립이 끝남.
        bool finished() const noexcept { return done; }
        bool isPaused() const noexcept { return paused; }
        /// 지난 update(또는 play) 에 들어간 컷(클립 안 번호, 순서대로).
        const Array<uint32_t>& enteredCuts() const noexcept { return entered; }
        /// 지난 update(또는 play) 에 들어간 컷에 걸린 태그(애니메이션 tags() 번호, 순서대로).
        const Array<uint32_t>& enteredTags() const noexcept { return taggedNow; }
        /// 지난 update 에서 접은 바퀴 수(머리말).
        uint32_t skippedLoops() const noexcept { return skipped; }
        /// 지금 컷 안에서 지난 시간(ns).
        uint64_t cutTime() const noexcept { return timeInCut; }

    private:
        const SpriteAnimation* anim = nullptr;
        uint32_t clipIndex = NONE;
        uint32_t step = 0;            // 재생 순서 안 자리(왕복은 0 … 2n−3)
        uint64_t timeInCut = 0;
        double carry = 0.0;           // 속도를 곱한 dt 의 1 ns 아래 나머지
        float speedScale = 1.0f;
        bool paused = false;
        bool done = false;
        uint32_t skipped = 0;
        Array<uint32_t> entered;
        Array<uint32_t> taggedNow;

        void enter(uint32_t cutInClip);
    };

    /// 컷 애니메이션 컴포넌트(윗단). 머리말 "컴포넌트". 복사·이동하지 않습니다.
    class SpriteAnimRenderer {
    public:
        /// 그릴 항목(씬 등록·Transform·정렬은 여기에 직접).
        RenderItem2D<> item;
        /// 재생기(play·질의는 여기에 직접). setAnimation 이 애니메이션을 물립니다.
        SpriteAnimator animator;

        SpriteAnimRenderer() = default;
        /// 묶음에 들어 있으면 빠집니다.
        ~SpriteAnimRenderer() { if (group) { group->drop(this); } }
        SpriteAnimRenderer(const SpriteAnimRenderer&) = delete;
        SpriteAnimRenderer& operator=(const SpriteAnimRenderer&) = delete;

        /// 애니메이션을 물리고 시트마다 머티리얼(mode, pipeline 은 만든 것)을 만듭니다. 재생은 멈춘 상태(play 로 시작).
        /// 묶이지 않은 애니메이션·머티리얼 생성 실패는 false(이전 상태 그대로).
        /// sampler 가 nullptr 이면 텍스처의 기본 샘플러(픽셀 아트는 NEAREST 샘플러를 주십시오).
        bool setAnimation(AssetRef<SpriteAnimation> animation, const SpritePipeline& pipeline, SpriteMode mode = SpriteMode::BLENDED,
                          const Sampler* sampler = nullptr);
        /// 스프라이트 색(RGBA8, 0xAABBGGRR). 다음 refresh 에서 반영.
        void setColor(uint32_t rgba) noexcept { color = rgba; dirty = true; }
        /// 애니메이터를 dt(ns)만큼 진행하고 refresh. 실패(묶음 갱신)는 false.
        bool tick(uint64_t dtNs);
        /// Manager 가 프레임마다 부름(dt 는 ns).
        void update(size_t dtNs, const Entity&) { tick(uint64_t(dtNs)); }
        /// 지금 컷을 묶음·항목에 반영합니다(컷·시트·색이 바뀌었을 때만 다시 씀). play 직후 바로 보이게 하려면 부르십시오.
        /// SpriteAnimGroup 에 들어 있으면 아무것도 하지 않고 true(묶음이 그림).
        bool refresh();

        const SpriteAnimation* animation() const noexcept { return anim.get(); }
        uint32_t getColor() const noexcept { return color; }
        /// 시트 i 의 머티리얼(색·높이·스페큘러는 여기에 — 장 부품이 머티리얼 애셋 값을 옮김, spec-53 J2D-2). setAnimation 전·범위 밖은 nullptr.
        SpriteMaterial* material(uint32_t sheet) noexcept { return sheet < materialCount ? &materials[sheet] : nullptr; }
        uint32_t materialCountOf() const noexcept { return materialCount; }
        /// 들어 있는 묶음(없으면 nullptr).
        const detail::SpriteAnimGroupBase* groupOf() const noexcept { return group; }

    private:
        template<Affine> friend class SpriteAnimGroup;
        detail::SpriteAnimGroupBase* group = nullptr;

        AssetRef<SpriteAnimation> anim;
        UniquePtr<SpriteMaterial[]> materials;
        uint32_t materialCount = 0;
        SpriteBatch batch;
        uint32_t shownSheet = ~0u, shownSprite = ~0u;
        uint32_t color = 0xFFFFFFFFu;
        bool dirty = true;
    };

    /// 같은 시트의 컷 애니메이션 렌더러 여럿을 그리기 한 번으로(머리말 "묶음"). 복사·이동하지 않습니다. tick 스레드 전용.
    template<Affine C>
    class SpriteAnimGroup final : public detail::SpriteAnimGroupBase {
        static_assert(!isShearingAffine(C), "전단이 생기는 커버리지(ROTATE_SCALE·AFFINE)는 Sprite 로 담을 수 없습니다");
    public:
        /// 그릴 항목(씬 등록·정렬은 여기에 직접, Transform 은 붙이지 않음 — 머리말).
        RenderItem2D<> item;

        SpriteAnimGroup() = default;
        /// 넣은 렌더러를 모두 풀어 줍니다(다음 refresh 부터 자기 항목으로 그림).
        ~SpriteAnimGroup() {
            for (const Member& m : members) { m.renderer->group = nullptr; m.renderer->dirty = true; }
        }
        SpriteAnimGroup(const SpriteAnimGroup&) = delete;
        SpriteAnimGroup& operator=(const SpriteAnimGroup&) = delete;

        /// 시트(묶인 것, 넣은 렌더러들의 애니메이션이 살려 둠)와 머티리얼을 정합니다. 이미 넣은 렌더러가 있거나 묶이지 않은 시트·머티리얼
        /// 생성 실패는 false(그대로). sampler 는 SpriteAnimRenderer::setAnimation 과 같음.
        bool setSheet(const SpriteSheet* s, const SpritePipeline& pipeline, SpriteMode mode = SpriteMode::BLENDED, const Sampler* sampler = nullptr) {
            if (members.size() || !s || !s->texture()) { YR_DEBUG_ALERT("SpriteAnimGroup::setSheet: 넣은 렌더러가 있거나 묶이지 않은 시트"); return false; }
            if (!material.create(pipeline, mode) || !material.setTexture(s->texture(), sampler)) { return false; }
            sheet = s;
            return true;
        }
        const SpriteSheet* getSheet() const noexcept { return sheet; }

        /// r 을 넣습니다(끝에). r 의 애니메이션이 이 묶음 시트 하나만 쓰지 않거나, 이미 묶음에 들었거나, nullptr 이면 false.
        /// transform 은 r 의 자리(전역)이고 넣어 둔 동안 살아 있어야 합니다. r 의 항목은 그리지 않게 됩니다(머티리얼을 비움).
        bool join(SpriteAnimRenderer* r, Transform<2, C>* transform) {
            if (!r || !transform || r->group || !sheet) { return false; }
            const SpriteAnimation* a = r->animation();
            if (!a || a->sheetCount() != 1 || a->sheet(0) != sheet) { return false; }
            members.pushBack(Member{ r, transform });
            r->group = this;
            r->item.setMaterial(nullptr);
            return true;
        }
        /// r 을 뺍니다(다음 refresh 부터 자기 항목으로 그림). 없으면 false.
        bool leave(SpriteAnimRenderer* r) {
            for (size_t i = 0; i < members.size(); ++i) {
                if (members[i].renderer != r) { continue; }
                erase(i);
                r->group = nullptr;
                r->dirty = true;
                return true;
            }
            return false;
        }
        uint32_t count() const noexcept { return uint32_t(members.size()); }

        /// 넣은 렌더러의 지금 컷을 넣은 순서대로 모아 묶음에 씁니다(클립이 없는 렌더러는 건너뜀). 실패(묶음 갱신)는 false.
        bool refresh() {
            sprites.clear();
            for (const Member& m : members) {
                const SpriteCut* cut = m.renderer->animator.currentCut();
                if (!cut) { continue; }
                Sprite s = sheet->sprite(cut->sprite);
                const vec2 p = m.transform->getGlobalPosition();
                const complex q = m.transform->getGlobalRotation();
                const vec2 k = m.transform->getGlobalScale();
                s.position = p;
                s.angle = std::atan2(q.im, q.re);
                s.size = vec2(s.size.x * k.x, s.size.y * k.y);
                s.color = m.renderer->getColor();
                sprites.pushBack(s);
            }
            if (!batch.update(sprites.data(), uint32_t(sprites.size()))) { return false; }
            batch.apply(&item);
            item.setMaterial(&material);
            return true;
        }
        /// Manager 가 프레임마다 부름(렌더러보다 뒤 우선순위로 — 머리말).
        void update(size_t, const Entity&) { refresh(); }

        void drop(SpriteAnimRenderer* r) noexcept override {
            for (size_t i = 0; i < members.size(); ++i) { if (members[i].renderer == r) { erase(i); return; } }
        }

    private:
        struct Member {
            SpriteAnimRenderer* renderer;
            Transform<2, C>* transform;
        };
        const SpriteSheet* sheet = nullptr;
        SpriteMaterial material;
        SpriteBatch batch;
        Array<Member> members;
        Array<Sprite> sprites;

        /// 넣은 순서를 지키며 i 를 뺍니다.
        void erase(size_t i) {
            for (size_t j = i + 1; j < members.size(); ++j) { members[j - 1] = members[j]; }
            members.popBack();
        }
    };
}

#endif // YR_SPRITE_ANIM_H_
