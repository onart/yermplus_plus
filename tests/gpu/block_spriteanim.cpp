// spriteanim 블록(spec-31 OS1c): 팩(gputest_spriteanim.yrpack — 텍스처 둘, 시트 JSON 둘, 컷 애니메이션 JSON 하나)을 애셋 관리자로
// 불러 SpriteAnimRenderer 로 그리고 CPU 기준과 비교합니다. 시트·애니 원본은 tests/gpu/sprites/, 텍스처는 make_textures.py 의 식.
// 장면(카메라 (0, 0), 지움 (32, 64, 96, 255)/255, SOLID·NEAREST, 항목 Transform 은 자리 + 4 배):
//   R1 walk tick 0          → a0(원점 (4, 8)).
//   R2 walk tick 150 ms     → a1(좌우 뒤집힘), 들어간 컷 [1], 태그 step.
//   R3 walk tick 4250 ms    → 접은 바퀴 9, 들어간 컷 [1 2 0 1 2], a2(원점 (0, 0), 16 높이).
//   R4 mix  tick 120 ms     → 왕복 0 → 1 → 2, b1(시트 B, 위아래 뒤집힘) — 시트가 바뀌어 머티리얼이 갈림.
//   R5 once tick 1000 ms    → 끝남, 마지막 컷 a0.
//   R6 엔티티 컴포넌트(Manager<SpriteAnimRenderer, 0, 0, Reap::MarkOnly>) walk 를 멈춘 채 → a0(프레임 update 가 와도 그대로).
//   G1~G3 묶음 SpriteAnimGroup<UNIFORM_SCALE_AFFINE>(시트 A, walk.anim — 시트 A 하나만 씀): walk tick 0·150·250 → a0·a1·a2, Transform 마다 자리·회전·균일 확대가 달라도
//         항목 하나·인스턴스 셋(그리기 한 번). hero.anim(시트 둘)을 쓰는 R4 는 join 거절, 넣은 렌더러의 자기 항목은 그리지 않음.
// 장면은 코드에 둡니다(spec-53 J2D-6): 렌더러를 손으로 tick 해 시각을 정하고(장의 SpriteAnim 은 프레임 시간으로 감), SpriteAnimGroup·join
// 거절·멈춘 컴포넌트처럼 장 부품에 없는 API 를 봅니다.
// 검사: 질의 칸(들어간 컷·태그·접은 바퀴·끝남·시트)과 모든 픽셀(텍셀 식 × NEAREST, 사각형·텍셀 경계 0.02 안은 뺌, 성분 차 0).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_generic_update.h"
#include "../../src/core/yr_texture_asset.h"
#include "../../src/platform/yr_file.h"
#include "../../src/scene/yr_sprite_anim.h"
#include "yr_gputest_spriteanim_yrpack.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdio>
#include "../../src/core/yr_array.h"

namespace yr {
    namespace {
        using SpriteAnimRenderers = Manager<SpriteAnimRenderer, 0, 0, Reap::MarkOnly>;
        using GroupTransform = Transform2D<Affine::UNIFORM_SCALE_AFFINE>;

        class SpriteAnimBlock final : public GpuTestBlock {
        public:
            static constexpr int TOLERANCE = 0;
            static constexpr uint32_t COUNT = 6;
            static constexpr uint32_t GROUPED = 3;
            static constexpr float SCALE = 4.0f;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.color[0].clear[0] = 32.0f / 255.0f; po.color[0].clear[1] = 64.0f / 255.0f; po.color[0].clear[2] = 96.0f / 255.0f; po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~SpriteAnimBlock() override {
                if (target) { view.removeTarget(target); }
                entity.destroy();
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!pipe.create()) { std::printf("[spriteanim] pipeline\n"); return false; }
                static bool attached = false;   // 팩은 떼지 않으므로 한 번만
                if (!attached) {
                    if (!attachAssetPack(yr_gputest_spriteanim_yrpack, yr_gputest_spriteanim_yrpack_size)) {
                        std::printf("[spriteanim] attachAssetPack (reason %u)\n", unsigned(lastAssetReason()));
                        return false;
                    }
                    attached = true;
                }
                {
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                    AssetManager assets(0);   // 스레드 없는 웹 빌드: 주문 자리에서 바로(K2)
#else
                    AssetManager assets(1);
#endif
                    assets.addLoader<Texture>();
                    assets.addLoader<SpriteSheet>();
                    assets.addLoader<SpriteAnimation>();
                    AssetReceipt<SpriteAnimation> slot, walkSlot;
                    assets.order<SpriteAnimation>("s/hero.anim", &slot);
                    assets.order<SpriteAnimation>("s/walk.anim", &walkSlot);
                    assets.wait(slot.order());
                    assets.wait(walkSlot.order());
                    if (slot.status() != AssetReceipt<SpriteAnimation>::Status::RECEIVED || walkSlot.status() != AssetReceipt<SpriteAnimation>::Status::RECEIVED) {
                        std::printf("[spriteanim] load: result %u %u detail %u %u\n", unsigned(slot.result()), unsigned(walkSlot.result()), slot.detail(), walkSlot.detail());
                        return false;
                    }
                    anim = slot.ref();
                    walkAnim = walkSlot.ref();
                }
                SamplerCreationOptions so;
                so.magFilter = so.minFilter = so.mipFilter = Filter::NEAREST;
                nearest = Graphics::createSampler(so);
                if (!nearest) { std::printf("[spriteanim] sampler\n"); return false; }

                SpriteAnimRenderer* r6 = entity.addComponent<SpriteAnimRenderers>().operator->();
                if (!r6) { std::printf("[spriteanim] component\n"); return false; }
                renderers[5] = r6;
                for (uint32_t i = 0; i < 5; ++i) { renderers[i] = &own[i]; }
                const char* clips[COUNT] = { "walk", "walk", "walk", "mix", "once", "walk" };
                const uint64_t ticks[COUNT] = { 0, 150, 4250, 120, 1000, 0 };
                for (uint32_t i = 0; i < COUNT; ++i) {
                    SpriteAnimRenderer& r = *renderers[i];
                    if (!r.setAnimation(anim, pipe, SpriteMode::SOLID, &nearest)) { std::printf("[spriteanim] setAnimation %u\n", i); return false; }
                    if (!r.animator.play(clips[i])) { std::printf("[spriteanim] play %u\n", i); return false; }
                    if (i == 5) { r.animator.pause(); }
                    if (!r.tick(ticks[i] * 1000000ull)) { std::printf("[spriteanim] tick %u\n", i); return false; }
                    positions[i] = vec2(60.0f + 100.0f * float(i), 120.0f);
                    transforms[i].setLocalPosition(positions[i]);
                    transforms[i].setLocalScale(vec2(SCALE, SCALE));
                    r.item.source.attachTo(&transforms[i]);
                    if (!scene.add(&r.item)) { std::printf("[spriteanim] scene add %u\n", i); return false; }
                }
                // 묶음: 렌더러 셋을 넣고, 넣은 렌더러의 항목도 씬에 두어(그리지 않아야 함) 확인합니다.
                if (walkAnim->sheet(0) != anim->sheet(0)) { std::printf("[spriteanim] sheet not shared\n"); return false; }   // 같은 경로 = 같은 시트(공유)
                if (!group.setSheet(walkAnim->sheet(0), pipe, SpriteMode::SOLID, &nearest)) { std::printf("[spriteanim] group sheet\n"); return false; }
                const uint64_t groupTicks[GROUPED] = { 0, 150, 250 };
                const float groupAngles[GROUPED] = { 0.0f, 0.3f, -0.5f };
                const float groupScales[GROUPED] = { 4.0f, 4.0f, 3.0f };
                for (uint32_t i = 0; i < GROUPED; ++i) {
                    SpriteAnimRenderer& r = grouped[i];
                    if (!r.setAnimation(walkAnim, pipe, SpriteMode::SOLID, &nearest) || !r.animator.play("walk") || !r.tick(groupTicks[i] * 1000000ull)) {
                        std::printf("[spriteanim] grouped %u\n", i);
                        return false;
                    }
                    groupPos[i] = vec2(100.0f + 130.0f * float(i), 270.0f);
                    groupAngle[i] = groupAngles[i];
                    groupScale[i] = groupScales[i];
                    groupT[i].setLocalPosition(groupPos[i]);
                    groupT[i].setLocalRotation(complex(std::cos(groupAngles[i]), std::sin(groupAngles[i])));
                    groupT[i].setLocalUniformScale(groupScales[i]);
                    r.item.source.attachTo(&groupT[i]);
                    if (!group.join(&r, &groupT[i]) || !scene.add(&r.item)) { std::printf("[spriteanim] join %u\n", i); return false; }
                }
                GroupTransform spare;
                const bool rejects = !group.join(renderers[3], &spare) && !group.join(&grouped[0], &spare) && group.count() == GROUPED;
                if (!group.refresh() || !scene.add(&group.item)) { std::printf("[spriteanim] group refresh\n"); return false; }
                const bool oneDraw = group.item.getGeometry().instanceCount == GROUPED && grouped[1].item.getMaterial() == nullptr;
                std::printf("[spriteanim] group: rejects %d, one draw of %u %d\n", int(rejects), group.item.getGeometry().instanceCount, int(oneDraw));
                if (!view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { std::printf("[spriteanim] view\n"); return false; }
                return rejects && oneDraw && checkStates();
            }

            void update(uint32_t) override {
                // R6 은 Manager 가 프레임마다 update 를 부르지만 멈춰 있어 그대로여야 함. 나머지는 손으로만 진행(결정적).
                for (uint32_t i = 0; i < COUNT; ++i) {
                    const SpriteCut* c = renderers[i]->animator.currentCut();
                    if (!c || c->sheet != expectSheet[i] || c->sprite != expectSprite[i]) { stateChanged = true; }
                }
            }

            bool passed() const override { return !stateChanged; }

            bool check(uint32_t, const ReadbackResult& img) override {
                if (img.format != TextureFormat::RGBA8_UNORM) { std::printf("[spriteanim] unexpected format %u\n", unsigned(img.format)); return false; }
                const uint32_t W = img.width, H = img.height;
                const uint8_t* pix = static_cast<const uint8_t*>(img.data);
                int checked = 0, skipped = 0, over = 0, maxDiff = 0, wx = -1, wy = -1, covered = 0;
                for (uint32_t py = 0; py < H; ++py) {
                    for (uint32_t px = 0; px < W; ++px) {
                        float c[4] = { 32.0f / 255.0f, 64.0f / 255.0f, 96.0f / 255.0f, 1.0f };
                        bool skip = false, any = false;
                        for (uint32_t i = 0; i < COUNT + GROUPED; ++i) {
                            const bool g = i >= COUNT;
                            const uint32_t gi = g ? i - COUNT : 0;
                            const SpriteSheet* sheet = anim->sheet(g ? 0 : expectSheet[i]);
                            const Sprite s = sheet->sprite(g ? groupSprite[gi] : expectSprite[i]);
                            const vec2 at = g ? groupPos[gi] : positions[i];
                            const float sc = g ? groupScale[gi] : SCALE, ca = std::cos(g ? groupAngle[gi] : 0.0f), sa = std::sin(g ? groupAngle[gi] : 0.0f);
                            const float dx = float(px) + 0.5f - at.x, dy = float(py) + 0.5f - at.y;
                            const float lx = (ca * dx + sa * dy) / sc, ly = (-sa * dx + ca * dy) / sc;
                            const float cx = lx / s.size.x + s.pivot.x, cy = ly / s.size.y + s.pivot.y;
                            const float ex = yr::min(std::abs(cx), std::abs(cx - 1.0f)) * s.size.x * sc;
                            const float ey = yr::min(std::abs(cy), std::abs(cy - 1.0f)) * s.size.y * sc;
                            if ((ex < 0.02f && cy > -0.01f && cy < 1.01f) || (ey < 0.02f && cx > -0.01f && cx < 1.01f)) { skip = true; }
                            if (!(cx >= 0 && cx < 1 && cy >= 0 && cy < 1)) { continue; }
                            const bool isA = g || expectSheet[i] == 0;
                            const float tw = isA ? 32.0f : 16.0f, th = 16.0f;
                            const float u = (s.uv.x + (s.uv.z - s.uv.x) * cx) * tw, v = (s.uv.y + (s.uv.w - s.uv.y) * cy) * th;
                            const float fu = u - std::floor(u), fv = v - std::floor(v);
                            if (yr::min(fu, 1 - fu) < 0.02f || yr::min(fv, 1 - fv) < 0.02f) { skip = true; }
                            const uint32_t tx = uint32_t(std::floor(u)), ty = uint32_t(std::floor(v));
                            uint32_t rgb[3];
                            if (isA) { rgb[0] = (tx * 8 + 4) & 255; rgb[1] = (ty * 16 + 8) & 255; rgb[2] = ((tx * 5 + ty * 3) * 9) & 255; }
                            else { rgb[0] = (255 - tx * 16) & 255; rgb[1] = (ty * 16) & 255; rgb[2] = 128; }
                            for (int k = 0; k < 3; ++k) { c[k] = float(rgb[k]) / 255.0f; }
                            c[3] = 1.0f;
                            any = true;
                        }
                        if (skip) { ++skipped; continue; }
                        if (any) { ++covered; }
                        const uint8_t* q = pix + (size_t(py) * W + px) * 4;
                        int diff = 0;
                        for (int k = 0; k < 4; ++k) { diff = yr::max(diff, std::abs(int(q[k]) - int(std::lround(yr::clamp(c[k], 0.0f, 1.0f) * 255.0f)))); }
                        ++checked;
                        if (diff > TOLERANCE) {
                            if (over < 8) { std::printf("[spriteanim] (%u,%u) got %u %u %u %u, want %ld %ld %ld %ld\n", px, py, q[0], q[1], q[2], q[3],
                                                        std::lround(c[0] * 255), std::lround(c[1] * 255), std::lround(c[2] * 255), std::lround(c[3] * 255)); }
                            ++over;
                        }
                        if (diff > maxDiff) { maxDiff = diff; wx = int(px); wy = int(py); }
                    }
                }
                std::printf("[spriteanim] %ux%u: checked %d (covered %d), skipped %d, over: %d, max %d at (%d,%d)\n", W, H, checked, covered, skipped, over, maxDiff, wx, wy);
                return covered > 0 && over == 0 && !stateChanged;
            }

        private:
            PassGraph* target = nullptr;
            SpritePipeline pipe;
            Sampler nearest;
            AssetRef<SpriteAnimation> anim, walkAnim;
            SpriteAnimRenderer own[5];
            SpriteAnimRenderer* renderers[COUNT] = {};
            Transform2D<> transforms[COUNT];
            vec2 positions[COUNT];
            SpriteAnimRenderer grouped[GROUPED];
            GroupTransform groupT[GROUPED];
            SpriteAnimGroup<Affine::UNIFORM_SCALE_AFFINE> group;
            vec2 groupPos[GROUPED];
            float groupAngle[GROUPED] = {};
            float groupScale[GROUPED] = {};
            uint32_t groupSprite[GROUPED] = {};
            uint32_t expectSheet[COUNT] = {};
            uint32_t expectSprite[COUNT] = {};
            bool stateChanged = false;
            Entity entity;
            Scene2D<> scene;
            View2D view;

            static bool sameList(const Array<uint32_t>& a, std::initializer_list<uint32_t> b) {
                if (a.size() != b.size()) { return false; }
                size_t i = 0;
                for (uint32_t v : b) { if (a[i++] != v) { return false; } }
                return true;
            }

            /// 질의 칸과 각 렌더러가 보이는 (시트, 스프라이트).
            bool checkStates() {
                const SpriteSheet* a = anim->sheet(0);
                const SpriteSheet* b = anim->sheet(1);
                if (!a || !b || anim->sheetCount() != 2) { std::printf("[spriteanim] sheets\n"); return false; }
                const uint32_t a0 = a->find("a0"), a1 = a->find("a1"), a2 = a->find("a2"), b1 = b->find("b1");
                const uint32_t sheets[COUNT] = { 0, 0, 0, 1, 0, 0 };
                groupSprite[0] = a0; groupSprite[1] = a1; groupSprite[2] = a2;
                for (uint32_t i = 0; i < GROUPED; ++i) {
                    const SpriteCut* c = grouped[i].animator.currentCut();
                    if (!c || c->sprite != groupSprite[i]) { std::printf("[spriteanim] G%u shows %u\n", i + 1, c ? c->sprite : 99u); return false; }
                }
                const uint32_t sprites[COUNT] = { a0, a1, a2, b1, a0, a0 };
                bool ok = true;
                for (uint32_t i = 0; i < COUNT; ++i) {
                    expectSheet[i] = sheets[i];
                    expectSprite[i] = sprites[i];
                    const SpriteCut* c = renderers[i]->animator.currentCut();
                    const bool here = c && c->sheet == sheets[i] && c->sprite == sprites[i];
                    if (!here) { std::printf("[spriteanim] R%u shows %u/%u\n", i + 1, c ? c->sheet : 99u, c ? c->sprite : 99u); }
                    ok = ok && here;
                }
                const SpriteAnimator& r2 = renderers[1]->animator;
                const SpriteAnimator& r3 = renderers[2]->animator;
                const SpriteAnimator& r4 = renderers[3]->animator;
                const SpriteAnimator& r5 = renderers[4]->animator;
                const bool q2 = sameList(r2.enteredCuts(), { 1 }) && r2.enteredTags().size() == 1 && StringView(anim->tags()[r2.enteredTags()[0]].name) == StringView("step");
                const bool q3 = sameList(r3.enteredCuts(), { 1, 2, 0, 1, 2 }) && r3.skippedLoops() == 9 && r3.enteredTags().size() == 2 && r3.cutTime() == 50000000ull;
                const bool q4 = sameList(r4.enteredCuts(), { 1, 2 }) && r4.cut() == 2 && r4.cutTime() == 20000000ull;
                const bool q5 = r5.finished() && r5.cut() == 1;
                std::printf("[spriteanim] states ok %d, walk150 %d, walk4250 %d, mix120 %d, once %d\n", int(ok), int(q2), int(q3), int(q4), int(q5));
                return ok && q2 && q3 && q4 && q5;
            }
        };
    }

    GpuTestBlock* createSpriteAnimBlock() { return new SpriteAnimBlock(); }
}
