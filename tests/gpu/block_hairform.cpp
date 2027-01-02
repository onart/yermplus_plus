// hairform 블록(spec-33 H7): 헤어의 꼴(HairForm)을 한 배치에 섞고, 실행 중에 바꾸고, 작게 그리는 셰이더로 넘어가도 그림이 맞는지 봅니다.
// 기준 그림은 없고 같은 실행에서 그린 그림끼리 맞댑니다(같은 GPU 라 바이트로 같아야 함). 머리는 모두 정지 자세입니다.
//   모양   DOWN(푼 머리), PONY(묶음 하나 — 묶음 자리가 가닥 점의 앞에 놓이는 것까지). 수가 서로 달라 머리마다의 칸이 어긋나면 드러남.
//   섞기   ① 한 패스에 DOWN 가닥(왼쪽)과 PONY 다발(오른쪽) = 저마다 따로 그린 것을 반씩 이은 것. 기본·카툰·굵힌 띠 외곽선에서.
//          ② 다발뿐인 배치(가닥 점 칸을 줄여 잡음)의 그림 = 섞인 배치(전부 잡음)의 그림.
//   바꾸기 ③ 모두 다발 → 하나만 가닥(칸을 다시 잡음) → 다시 다발. 저마다 처음부터 그 꼴이던 그림과 같음.
//   꼴     ④ 다발의 윤곽이 가닥의 윤곽과 비슷하고(겹침 / 합 0.8 이상) 그림은 다름.
//   크기   ⑤ 결 한 칸이 1.1 픽셀인 높이(이 보기에서 187.5)를 사이에 두고: 같은 쪽끼리 같고, 양쪽은 다름. 결이 없는 카툰은 높이를 타지 않음.
//   앞뒤   ⑥ 덮개 없이 BEHIND·FRONT 로 나눠 그린 것 = 한 번에 그린 것(결 있는 셰이더와 없는 셰이더, 성분 차 2 까지).
//   MSAA   ⑦ 표본 4 로 ① 의 기본 음영. 바이트로는 못 견줌 — 같은 것을 다시 그려도 가장자리의 몇 ~ 백 몇십 픽셀이 실행마다 흔들림(2027-01 d3d11·NVIDIA.
//          표본 1 이면 늘 같고, 알파 투 커버리지를 꺼도 남고, 표본 8 이면 가닥 꼴도 그럼). 그래서 나머지는 모두 표본 1 이고 여기서만 수에 상한을 둠.
//   애니   덩어리 꼴(HairForm::LOCKS)을 setLook 이 고르는 그대로: 가닥·다발과 한 패스에 섞은 것(기본 음영과 애니, 표본 4 도), 덩어리뿐인 배치, 다발 → 덩어리 → 가닥으로
//          바꾸기, 높이를 안 타는 것, 앞뒤로 나눈 것(덮개를 씌워서도), 다발·가닥과 다른 그림인 것, 전용 색을 쓰는 것.
//   그림체 setLook(PAINT) 의 마른 끝과 가벼운 판: 애니·서로와 한 패스에 섞은 것, 높이를 안 타는 것, 값 셋(결·색 차·마른 끝)이 저마다 먹는 것, 가닥 꼴에서는 카툰과 같은 것,
//          덮개로 앞뒤를 나눈 것.
//   알림이 늘지 않음. 찍는 그림은 지우기만.
// 환경 변수 YR_HAIRFORM_DRAWSIM=1 이면 시뮬과 펴기를 그리기로 돕니다(GLES 3.0·WebGL 2 는 늘 그 길).
#if defined(YR_HAIR)
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/physvis/yr_hair_batch.h"
#include "../../src/physvis/yr_hair_groom.h"
#include "../../src/physvis/yr_hair_material.h"
#include "physvis/hair_strand_frag_yrsh.h"
#include "physvis/hair_strand_toon_frag_yrsh.h"
#include "physvis/hair_strand_toon_side_frag_yrsh.h"

#include <cstdlib>
#include <cstring>

namespace yr {
    namespace {
        class HairFormBlock final : public GpuTestBlock {
        public:
            bool setup(PassGraph& target) override {
                if (!HairBatch::supported()) {
                    skipped = true;
                    GpuTest::skipped("HAIR");
                    return true;
                }
                alertsBefore = debugAlertCount();
                const char* const way = std::getenv("YR_HAIRFORM_DRAWSIM");
                drawSim = way && way[0] == '1';

                HairGrowOptions grow;
                HairScatterOptions scatter;
                scatter.strandDensity = 4000;
                scatter.clumpDensity = 150;
                if (!grooms[DOWN].grow(grow) || !grooms[DOWN].scatter(scatter)) { YR_LOG("[hairform] groom\n"); return false; }
                HairTie tie;
                tie.region[0] = vec4(0.0f, 0.0f, -1.0f, -0.62f);
                tie.position = vec3(0.0f, 0.55f, -1.12f);
                tie.axis = vec3(0.0f, 0.35f, -1.0f);
                tie.radius = 0.17f;
                grooms[PONY].ties.pushBack(tie);
                scatter.strandDensity = 6000;
                scatter.clumpDensity = 110;
                if (!grooms[PONY].grow(grow) || !grooms[PONY].scatter(scatter)) { YR_LOG("[hairform] groom with a tie\n"); return false; }
                YR_LOG("[hairform] draw sim %u, strands/clumps %u/%u and %u/%u\n", drawSim ? 1u : 0u, unsigned(grooms[DOWN].strands().size()), unsigned(grooms[DOWN].clumps().size()),
                       unsigned(grooms[PONY].strands().size()), unsigned(grooms[PONY].clumps().size()));

                for (Scene& s : scenes) {
                    if (!s.hair.create(drawSim, grooms)) { YR_LOG("[hairform] batch\n"); return false; }
                }
                // ① 섞은 것, 저마다 따로, ② 와 견줄 푼 머리의 다발.
                Scene& mixed = scenes[MIXED];
                for (uint32_t look = 0; look < LOOKS; ++look) {
                    HairView left = view(HairForm::STRANDS, -0.5f), right = view(HairForm::CLUMPS, 0.5f);
                    left.toon.enabled = right.toon.enabled = look == 1;
                    left.outline = right.outline = look == 2 ? HairOutline::SHELL : HairOutline::NONE;
                    const uint32_t group = look * 3;
                    mixed.add(DOWN, left, group);
                    mixed.add(PONY, right, group);
                    mixed.add(DOWN, left, group + 1);
                    mixed.add(PONY, right, group + 2);
                }
                mixed.add(DOWN, view(HairForm::CLUMPS, -0.5f), LOOKS * 3);
                mixed.add(PONY, view(HairForm::STRANDS, 0.5f), LOOKS * 3 + 1);
                // 애니 덩어리를 가닥·다발과. 차례: 섞은 것 둘, 저마다 따로 넷, 기본 음영으로 섞은 것과 덩어리만(다발 쪽은 ① 의 것).
                const HairView lockLeft = styled(HairLook::ANIME, false, -0.5f), lockRight = styled(HairLook::ANIME, false, 0.5f);
                const HairView clumpLeft = styled(HairLook::TOON, true, -0.5f), strandRight = styled(HairLook::TOON, false, 0.5f);
                mixed.add(DOWN, lockLeft, LOCK_STRAND);
                mixed.add(PONY, strandRight, LOCK_STRAND);
                mixed.add(DOWN, clumpLeft, CLUMP_LOCK);
                mixed.add(PONY, lockRight, CLUMP_LOCK);
                mixed.add(DOWN, lockLeft, DOWN_LOCKS);
                mixed.add(PONY, strandRight, PONY_TOON);
                mixed.add(DOWN, clumpLeft, DOWN_TOON_CLUMPS);
                mixed.add(PONY, lockRight, PONY_LOCKS);
                mixed.add(DOWN, styled(HairLook::TOON, false, -0.5f), DOWN_TOON);
                mixed.add(DOWN, view(HairForm::LOCKS, -0.5f), PLAIN_LOCK_CLUMP);
                mixed.add(PONY, view(HairForm::CLUMPS, 0.5f), PLAIN_LOCK_CLUMP);
                mixed.add(DOWN, view(HairForm::LOCKS, -0.5f), PLAIN_LOCKS);
                // 그림체를 애니와, 그리고 마른 끝과 가벼운 판을 함께(셰이더가 셋).
                const HairView paintLeft = styled(HairLook::PAINT, false, -0.5f), paintRight = styled(HairLook::PAINT, false, 0.5f), lightLeft = styled(HairLook::PAINT, true, -0.5f);
                mixed.add(DOWN, paintLeft, PAINT_LOCK);
                mixed.add(PONY, lockRight, PAINT_LOCK);
                mixed.add(DOWN, lightLeft, PAINT_PAIR);
                mixed.add(PONY, paintRight, PAINT_PAIR);
                mixed.add(DOWN, paintLeft, DOWN_PAINT);
                mixed.add(DOWN, lightLeft, DOWN_PAINT_LIGHT);
                mixed.add(PONY, paintRight, PONY_PAINT);
                scenes[LOCKS_ONLY].add(DOWN, lockLeft, 0);
                scenes[LOCKS_ONLY].add(PONY, lockRight, 1);
                scenes[LOCK_SWITCHED].add(DOWN, clumpLeft, 0);
                scenes[LOCK_SWITCHED].add(PONY, lockRight, 1);
                // ② 다발뿐.
                scenes[CLUMPS_ONLY].add(DOWN, view(HairForm::CLUMPS, -0.5f), 0);
                scenes[CLUMPS_ONLY].add(PONY, view(HairForm::CLUMPS, 0.5f), 1);
                // ③ 푼 머리의 꼴을 update 가 바꿈.
                scenes[SWITCHED].add(DOWN, view(HairForm::CLUMPS, -0.5f), 0);
                scenes[SWITCHED].add(PONY, view(HairForm::CLUMPS, 0.5f), 1);
                // 덩어리의 전용 색과 견줄 머티리얼 둘: 카툰 가닥의 색에 전용 색만 기본 음영의 것, 전용 색이 아예 없는 것.
                const ShaderModule toonStrand = Graphics::createShaderModule({ hair_strand_toon_frag_yrsh, hair_strand_toon_frag_yrsh_size });
                const ShaderModule toonSide = Graphics::createShaderModule({ hair_strand_toon_side_frag_yrsh, hair_strand_toon_side_frag_yrsh_size });
                const ShaderModule plainStrand = Graphics::createShaderModule({ hair_strand_frag_yrsh, hair_strand_frag_yrsh_size });
                HairMaterialOptions mo;
                mo.strand = &toonStrand;
                mo.strandSide = &toonSide;
                if (!toonStrand || !toonSide || !plainStrand || !noLockMaterial.create(mo)) { YR_LOG("[hairform] material\n"); return false; }
                mo.lock = &plainStrand;
                if (!otherLockMaterial.create(mo)) { YR_LOG("[hairform] material with a lock color\n"); return false; }
                // 덮개: 모두 덮는 네모 그림을 머리 가운데 높이에 — 그 높이의 마디는 뒤, 위아래는 앞.
                const uint8_t solid[4] = { 255, 255, 255, 255 };
                HairCover picture;
                picture.mask = solid;
                picture.width = picture.height = 2;
                picture.center = vec3(0.0f, 0.3f, 1.2f);
                picture.right = vec3(1.6f, 0.0f, 0.0f);
                picture.up = vec3(0.0f, 0.5f, 0.0f);
                Scene& covered = scenes[COVERED];
                const uint32_t cover = covered.hair.batch->addCover(picture);
                if (cover == HairBatch::NONE) { YR_LOG("[hairform] cover\n"); return false; }
                for (uint32_t i = 0; i < COVERED_VIEWS; ++i) {
                    HairView v = styled(HairLook::ANIME, true, -0.5f);
                    if (i == BEHIND_NO_LOCK || i == FRONT_NO_LOCK) { v.material = &noLockMaterial; }
                    if (i >= PAINT_BOTH) { v.setLook(HairLook::PAINT, i >= LIGHT_BOTH); }
                    covered.add(DOWN, v, i);
                    covered.hair.batch->setCovers(covered.heads[i].head, &cover, 1);
                }
                // ⑤·⑥ 결. 찍는 높이는 늘 H 이고 알려 주는 높이만 바꿈.
                for (uint32_t i = 0; i < GRAIN_VIEWS; ++i) {
                    HairView v = view(HairForm::CLUMPS, -0.5f);
                    v.targetHeight = grainHeights[i];
                    v.toon.enabled = i == TOON_LARGE || i == TOON_SMALL;
                    if (i >= PAINT_LARGE) {
                        v.setLook(HairLook::PAINT, i == PAINT_LIGHT);
                        if (i == PAINT_NO_BRISTLE) { v.paint.bristle = 0.0f; }
                        if (i == PAINT_NO_VARIETY) { v.paint.variety = 0.0f; }
                        if (i == PAINT_DRIER) { v.paint.dry = 1.8f; }
                        if (i >= PAINT_STRANDS) { v.form = HairForm::STRANDS; v.paint.enabled = i == PAINT_STRANDS; }
                    } else if (i >= LOCK_LARGE) {
                        v.setLook(HairLook::ANIME, i != LOCK_SHELL && i != SPLIT_SHELL);
                        if (i == LOCK_OTHER_COLOR) { v.material = &otherLockMaterial; }
                    }
                    scenes[GRAIN].add(DOWN, v, i);
                }

                // 배치마다 그룹 하나에 타깃 하나.
                const uint32_t groups[ROWS] = { MIXED_GROUPS, 2, 2, 2, 2, GRAIN_VIEWS, COVERED_VIEWS, 6 };
                int key = 0;
                for (uint32_t s = 0; s < ROWS; ++s) {
                    HairBatch* const hair = scenes[s == SMOOTHED ? uint32_t(MIXED) : s].hair.batch.get();
                    for (uint32_t g = 0; g < groups[s]; ++g) {
                        Picture& p = pictures[s][g];
                        RenderPassCreationOptions ro;
                        ro.width = W;
                        ro.height = H;
                        ro.sampleCount = s == SMOOTHED ? 4 : 1;
                        ro.color[0].format = TextureFormat::RGBA8_UNORM;
                        ro.color[0].clear[2] = 1.0f;   // 파랑 — 머리카락은 파랑이 적음
                        ro.color[0].clear[3] = 1.0f;
                        ro.color[0].copySource = true;
                        ro.depth.format = TextureFormat::D32_FLOAT;
                        RenderPass pass = Graphics::createRenderPass(ro);
                        p.copy = pass ? Graphics::createColorCopyTarget(pass, 0, CopyTargetKind::BUFFER) : CopyTarget();
                        if (!p.copy) { YR_LOG("[hairform] target (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                        p.recorder.hair = hair;
                        p.recorder.group = s == SMOOTHED ? smoothedGroups[g] : g;
                        p.recorder.split = s == GRAIN && (g == SPLIT_GRAIN || g == SPLIT_SMOOTH || g == SPLIT_LOCKS || g == SPLIT_SHELL);
                        if (s == COVERED) {
                            p.recorder.split = g == COVERED_SPLIT || g == PAINT_SPLIT || g == LIGHT_SPLIT;
                            p.recorder.side = g == BEHIND_ONLY || g == BEHIND_NO_LOCK || g == PAINT_BEHIND || g == LIGHT_BEHIND ? HairSide::BEHIND
                                            : g == FRONT_ONLY || g == FRONT_NO_LOCK || g == PAINT_FRONT || g == LIGHT_FRONT ? HairSide::FRONT : HairSide::BOTH;
                        }
                        p.node = makeUnique<PassGraph>(pass, &p.recorder);
                        p.node->setPredecessor(0, hair);
                        target.setPredecessor(key++, p.node.get());
                    }
                }
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped || finished) { return; }
                // 앞 프레임에 복사한 것을 읽음. 단계 k(0 ~ 2)는 프레임 k * 3 + 1 ~ k * 3 + 3, 복사는 그 마지막에 — 틀은 찍는 프레임(기본 10) 뒤로 노드를 돌리지 않음.
                const uint32_t stage = (frame - 1) / 3, step = (frame - 1) % 3;
                if (step == 0 && stage >= 1 && stage <= STAGES) { read(stage - 1); }
                if (stage >= STAGES && pending == 0) { finish(); return; }
                Scene& switched = scenes[SWITCHED];
                switched.heads[0].view.form = stage == 1 ? HairForm::STRANDS : HairForm::CLUMPS;
                scenes[LOCK_SWITCHED].heads[0].view = stage == 0 ? styled(HairLook::TOON, true, -0.5f) : styled(stage == 1 ? HairLook::ANIME : HairLook::TOON, false, -0.5f);
                for (Scene& s : scenes) {
                    for (const Shown& h : s.heads) { s.hair.batch->show(h.head, h.view, h.group); }
                    if (!s.hair.batch->commit()) { YR_LOG("[hairform] commit, frame %u\n", frame); ok = false; }
                }
                if (step != 2 || stage >= STAGES) { return; }
                for (uint32_t s = 0; s < ROWS; ++s) {
                    if (stage > 0 && s != SWITCHED && s != LOCK_SWITCHED) { continue; }
                    for (Picture& p : pictures[s]) {
                        if (p.node) { p.node->copyColorAfter(0, p.copy); }
                    }
                }
            }

            bool busy() const override { return !skipped && !finished; }
            bool passed() const override { return skipped || (finished && ok); }

        private:
            static constexpr uint32_t W = 512, H = 256, LOOKS = 3, STAGES = 3;
            /// 배치 MIXED 에서 애니 덩어리의 그룹들(앞은 ① 과 ② 의 것).
            enum LockGroup : uint32_t { LOCK_STRAND = LOOKS * 3 + 2, CLUMP_LOCK, DOWN_LOCKS, PONY_TOON, DOWN_TOON_CLUMPS, PONY_LOCKS, DOWN_TOON, PLAIN_LOCK_CLUMP, PLAIN_LOCKS,
                                        PAINT_LOCK, PAINT_PAIR, DOWN_PAINT, DOWN_PAINT_LIGHT, PONY_PAINT, MIXED_GROUPS };
            static constexpr uint32_t MAX_GROUPS = MIXED_GROUPS;
            static constexpr uint32_t smoothedGroups[6] = { 0, 1, 2, LOCK_STRAND, DOWN_LOCKS, PONY_TOON };
            enum StyleId : uint32_t { DOWN, PONY, STYLES };
            /// SMOOTHED 는 배치 MIXED 를 표본 4 로 한 번 더 그린 줄(⑦).
            enum SceneId : uint32_t { MIXED, CLUMPS_ONLY, SWITCHED, LOCK_SWITCHED, LOCKS_ONLY, GRAIN, COVERED, SCENES, SMOOTHED = SCENES, ROWS };
            /// 결의 보기들. 0 은 높이를 안 알려 준 것(늘 결을 넣음).
            enum GrainView : uint32_t { UNKNOWN, LARGE, LARGER, SMALL, SMALLER, TOON_LARGE, TOON_SMALL, SPLIT_GRAIN, SPLIT_SMOOTH,
                                        LOCK_LARGE, LOCK_SMALL, SPLIT_LOCKS, LOCK_SHELL, SPLIT_SHELL, LOCK_OTHER_COLOR,
                                        PAINT_LARGE, PAINT_SMALL, PAINT_LIGHT, PAINT_NO_BRISTLE, PAINT_NO_VARIETY, PAINT_DRIER, PAINT_STRANDS, TOON_STRANDS, GRAIN_VIEWS };
            /// 덮개를 쓴 덩어리의 보기들. NO_LOCK 둘은 전용 색이 없는 머티리얼(가닥의 앞뒤 셰이더로 나뉨).
            enum CoveredView : uint32_t { COVERED_BOTH, COVERED_SPLIT, BEHIND_ONLY, FRONT_ONLY, BEHIND_NO_LOCK, FRONT_NO_LOCK,
                                          PAINT_BOTH, PAINT_SPLIT, PAINT_BEHIND, PAINT_FRONT, LIGHT_BOTH, LIGHT_SPLIT, LIGHT_BEHIND, LIGHT_FRONT, COVERED_VIEWS };
            static constexpr float grainHeights[GRAIN_VIEWS] = { 0.0f, 200.0f, 400.0f, 175.0f, 100.0f, 400.0f, 100.0f, 400.0f, 100.0f, 400.0f, 100.0f, 400.0f, 256.0f, 256.0f, 400.0f,
                                                                 400.0f, 100.0f, 400.0f, 400.0f, 400.0f, 400.0f, 256.0f, 256.0f };
            using Image = Array<uint8_t>;

            struct Hair {
                UniquePtr<HairBatch> batch;
                uint32_t styles[STYLES] = {};
                bool create(bool drawSim, const HairGroom* grooms) {
                    batch = makeUnique<HairBatch>();
                    batch->setDrawSim(drawSim);
                    if (!batch->create()) { return false; }
                    for (uint32_t i = 0; i < STYLES; ++i) {
                        styles[i] = batch->addStyle(grooms[i]);
                        if (styles[i] == HairBatch::NONE) { return false; }
                    }
                    return true;
                }
            };
            struct Shown { uint32_t head, group; HairView view; };
            struct Scene {
                Hair hair;
                Array<Shown> heads;
                void add(StyleId style, const HairView& view, uint32_t group) { heads.pushBack(Shown{ hair.batch->addHead(hair.styles[style]), group, view }); }
            };
            struct Recorder final : PassRecorder {
                HairBatch* hair = nullptr;
                uint32_t group = 0;
                bool split = false;
                HairSide side = HairSide::BOTH;
                void record(RenderPass& pass) override {
                    if (!split) { hair->draw(pass, group, side); return; }
                    hair->draw(pass, group, HairSide::BEHIND);
                    hair->draw(pass, group, HairSide::FRONT);
                }
            };
            struct Picture {
                Recorder recorder;
                UniquePtr<PassGraph> node;
                CopyTarget copy;
            };
            struct Read { HairFormBlock* self; Image* into; };

            /// 머리 하나가 타깃의 반쪽에 드는 보기(눈에서 5, 앞에서).
            static HairView view(HairForm form, float shiftX) {
                HairView v;
                v.tanY = 0.3f;
                v.tanX = 0.3f * float(W) / float(H);
                v.shiftX = shiftX;
                v.light = vec3(0.3f, 0.6f, 0.74f).normal();
                v.bandColor = vec3(0.6f, 0.2f, 0.1f);
                v.form = form;
                v.targetHeight = float(H);
                v.drawHead = false;
                return v;
            }

            static HairView styled(HairLook look, bool light, float shiftX) {
                HairView v = view(HairForm::STRANDS, shiftX);
                v.setLook(look, light);
                return v;
            }

            void read(uint32_t stage) {
                for (uint32_t s = 0; s < ROWS; ++s) {
                    if (stage > 0 && s != SWITCHED && s != LOCK_SWITCHED) { continue; }
                    for (uint32_t g = 0; g < MAX_GROUPS; ++g) {
                        if (!pictures[s][g].node) { continue; }
                        Read& q = reads[requested++];
                        q = { this, s == SWITCHED || s == LOCK_SWITCHED ? &switchedImages[s == SWITCHED ? 0 : 1][stage][g] : &images[s][g] };
                        ++pending;
                        Graphics::readback(pictures[s][g].copy, &HairFormBlock::onRead, &q);
                    }
                }
            }

            static void onRead(const ReadbackResult& r, void* user) {
                const Read& q = *static_cast<Read*>(user);
                --q.self->pending;
                if (r.result != GfxResult::OK || !r.data || r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[hairform] readback: result %u format %u\n", unsigned(r.result), unsigned(r.format));
                    q.self->ok = false;
                    return;
                }
                q.into->resize(size_t(W) * H * 4);
                for (uint32_t y = 0; y < H; ++y) { std::memcpy(q.into->data() + size_t(y) * W * 4, static_cast<const uint8_t*>(r.data) + size_t(y) * r.rowBytes, size_t(W) * 4); }
            }

            /// 가로 [from, to) 에서 성분 차가 over 를 넘는 픽셀 수. 못 읽은 그림이면 모두.
            static uint32_t differ(const Image& a, const Image& b, uint32_t over, uint32_t from = 0, uint32_t to = W) {
                if (a.empty() || b.empty()) { return (to - from) * H; }
                uint32_t n = 0;
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = from; x < to; ++x) {
                        const uint8_t *p = a.data() + (size_t(y) * W + x) * 4, *q = b.data() + (size_t(y) * W + x) * 4;
                        bool off = false;
                        for (uint32_t c = 0; c < 4; ++c) { off = off || uint32_t(p[c] > q[c] ? p[c] - q[c] : q[c] - p[c]) > over; }
                        n += off ? 1 : 0;
                    }
                }
                return n;
            }
            static bool isHair(const Image& a, uint32_t x, uint32_t y) { return !a.empty() && a[(size_t(y) * W + x) * 4 + 2] < 128; }
            static uint32_t hairPixels(const Image& a, uint32_t from, uint32_t to) {
                uint32_t n = 0;
                for (uint32_t y = 0; y < H; ++y) { for (uint32_t x = from; x < to; ++x) { n += isHair(a, x, y) ? 1 : 0; } }
                return n;
            }

            void expect(bool good, const char* what, uint32_t value) {
                YR_LOG("[hairform] %s %s (%u)\n", good ? "ok  " : "FAIL", what, value);
                ok = ok && good;
            }
            void same(const Image& a, const Image& b, const char* what) { const uint32_t n = differ(a, b, 0); expect(n == 0, what, n); }

            void finish() {
                finished = true;
                const Image* const m = images[MIXED];
                static const char* const lookNames[LOOKS] = { "mixed forms in one pass = each alone", "mixed forms, toon", "mixed forms, shell outline" };
                for (uint32_t look = 0; look < LOOKS; ++look) {
                    const Image &both = m[look * 3], &left = m[look * 3 + 1], &right = m[look * 3 + 2];
                    // 맞댐이 뜻이 있으려면 저마다 제 반쪽에만, 넉넉히 있어야 함.
                    const uint32_t stray = hairPixels(left, W / 2, W) + hairPixels(right, 0, W / 2);
                    const uint32_t least = hairPixels(left, 0, W / 2) < hairPixels(right, W / 2, W) ? hairPixels(left, 0, W / 2) : hairPixels(right, W / 2, W);
                    expect(stray == 0, "each head stays in its half", stray);
                    expect(least > 5000, "each head is drawn", least);
                    const uint32_t n = differ(both, left, 0, 0, W / 2) + differ(both, right, 0, W / 2, W);
                    expect(n == 0, lookNames[look], n);
                }
                const Image &downStrands = m[1], &ponyClumps = m[2], &downClumps = m[LOOKS * 3], &ponyStrands = m[LOOKS * 3 + 1];
                same(images[CLUMPS_ONLY][0], downClumps, "clumps only (small point buffer) = mixed batch, loose hair");
                same(images[CLUMPS_ONLY][1], ponyClumps, "clumps only (small point buffer) = mixed batch, tied hair");
                same(switchedImages[0][0][0], downClumps, "before the switch: clumps");
                same(switchedImages[0][1][0], downStrands, "switched to strands");
                same(switchedImages[0][1][1], ponyClumps, "the other head while the first is strands");
                same(switchedImages[0][2][0], downClumps, "switched back to clumps");
                same(switchedImages[0][2][1], ponyClumps, "the other head after switching back");

                const Image* const pairs[2][2] = { { &downStrands, &downClumps }, { &ponyStrands, &ponyClumps } };
                for (const auto& p : pairs) {
                    uint32_t either = 0, shared = 0;
                    for (uint32_t y = 0; y < H; ++y) {
                        for (uint32_t x = 0; x < W; ++x) {
                            const bool a = isHair(*p[0], x, y), b = isHair(*p[1], x, y);
                            either += a || b ? 1 : 0;
                            shared += a && b ? 1 : 0;
                        }
                    }
                    const uint32_t percent = either ? shared * 100 / either : 0, n = differ(*p[0], *p[1], 8);
                    expect(percent >= 80, "outline of clumps over strands, percent shared", percent);
                    expect(n > 1000, "clumps and strands are not the same picture", n);
                }

                const Image* const g = images[GRAIN];
                same(g[UNKNOWN], g[LARGE], "grain: no height given = just above the limit");
                same(g[LARGE], g[LARGER], "grain: just above = far above");
                same(g[SMALL], g[SMALLER], "no grain: just below = far below");
                const uint32_t across = differ(g[LARGE], g[SMALL], 8);
                expect(across > 100, "the two sides of the limit use different shaders", across);
                same(g[TOON_LARGE], g[TOON_SMALL], "toon clumps do not depend on the height");
                const uint32_t withGrain = differ(g[SPLIT_GRAIN], g[LARGER], 2), without = differ(g[SPLIT_SMOOTH], g[SMALLER], 2);
                expect(withGrain == 0, "behind + front = both, grain", withGrain);
                expect(without == 0, "behind + front = both, no grain", without);

                // 애니 덩어리.
                const Image &downLocks = m[DOWN_LOCKS], &ponyLocks = m[PONY_LOCKS];
                const uint32_t lockStray = hairPixels(downLocks, W / 2, W) + hairPixels(ponyLocks, 0, W / 2);
                const uint32_t lockLeast = hairPixels(downLocks, 0, W / 2) < hairPixels(ponyLocks, W / 2, W) ? hairPixels(downLocks, 0, W / 2) : hairPixels(ponyLocks, W / 2, W);
                expect(lockStray == 0, "locks stay in their half", lockStray);
                expect(lockLeast > 5000, "locks are drawn", lockLeast);
                uint32_t n = differ(m[LOCK_STRAND], downLocks, 0, 0, W / 2) + differ(m[LOCK_STRAND], m[PONY_TOON], 0, W / 2, W);
                expect(n == 0, "locks beside toon strands in one pass = each alone", n);
                n = differ(m[CLUMP_LOCK], m[DOWN_TOON_CLUMPS], 0, 0, W / 2) + differ(m[CLUMP_LOCK], ponyLocks, 0, W / 2, W);
                expect(n == 0, "locks beside toon clumps in one pass = each alone", n);
                n = differ(m[PLAIN_LOCK_CLUMP], m[PLAIN_LOCKS], 0, 0, W / 2) + differ(m[PLAIN_LOCK_CLUMP], ponyClumps, 0, W / 2, W);
                expect(n == 0, "locks beside clumps, plain shading", n);
                same(images[LOCKS_ONLY][0], downLocks, "locks only (small point buffer) = mixed batch, loose hair");
                same(images[LOCKS_ONLY][1], ponyLocks, "locks only (small point buffer) = mixed batch, tied hair");
                same(switchedImages[1][0][0], m[DOWN_TOON_CLUMPS], "before the switch: toon clumps");
                same(switchedImages[1][1][0], downLocks, "switched to locks");
                same(switchedImages[1][2][0], m[DOWN_TOON], "switched from locks to toon strands");
                for (uint32_t stage = 0; stage < STAGES; ++stage) { same(switchedImages[1][stage][1], ponyLocks, "locks while the other head switches"); }
                const Image* const others[] = { &m[DOWN_TOON_CLUMPS], &m[DOWN_TOON] };
                for (const Image* o : others) {
                    n = differ(downLocks, *o, 8);
                    expect(n > 1000, "locks are not the picture of the other forms", n);
                }
                n = differ(m[PLAIN_LOCKS], downClumps, 8);
                expect(n > 1000, "locks are not clumps in plain shading", n);
                same(g[LOCK_LARGE], g[LOCK_SMALL], "locks do not depend on the height");
                n = differ(g[SPLIT_LOCKS], g[LOCK_LARGE], 2);
                expect(n == 0, "behind + front = both, locks", n);
                n = differ(g[SPLIT_SHELL], g[LOCK_SHELL], 2);
                expect(n == 0, "behind + front = both, locks with outline", n);
                n = differ(g[LOCK_LARGE], g[LOCK_OTHER_COLOR], 8);
                expect(n > 1000, "locks use the lock color of the material", n);
                n = differ(g[LOCK_SHELL], g[LOCK_LARGE], 8);
                expect(n > 200, "the outline of locks is drawn", n);

                // 덮개로 나눈 것. 나뉘는 자리는 전용 색이 없는 머티리얼(가닥의 앞뒤 셰이더)과 같아야 함.
                const Image* const c = images[COVERED];
                n = differ(c[COVERED_SPLIT], c[COVERED_BOTH], 2);
                expect(n == 0, "behind + front = both, covered locks", n);
                for (uint32_t i = 0; i < 2; ++i) {
                    const Image &half = c[BEHIND_ONLY + i], &other = c[BEHIND_NO_LOCK + i];
                    const uint32_t some = hairPixels(half, 0, W), all = hairPixels(c[COVERED_BOTH], 0, W);
                    expect(some > 500 && some + 500 < all, i ? "front of the cover is a part" : "behind the cover is a part", some);
                    uint32_t apart = 0;
                    for (uint32_t y = 0; y < H; ++y) { for (uint32_t x = 0; x < W; ++x) { apart += isHair(half, x, y) != isHair(other, x, y) ? 1 : 0; } }
                    expect(!half.empty() && !other.empty() && apart <= 50, i ? "front part ends where strands would" : "behind part ends where strands would", apart);
                }

                // 그림체.
                const Image &downPaint = m[DOWN_PAINT], &downLight = m[DOWN_PAINT_LIGHT], &ponyPaint = m[PONY_PAINT];
                n = differ(m[PAINT_LOCK], downPaint, 0, 0, W / 2) + differ(m[PAINT_LOCK], ponyLocks, 0, W / 2, W);
                expect(n == 0, "paint beside anime locks in one pass = each alone", n);
                n = differ(m[PAINT_PAIR], downLight, 0, 0, W / 2) + differ(m[PAINT_PAIR], ponyPaint, 0, W / 2, W);
                expect(n == 0, "light paint beside paint in one pass = each alone", n);
                n = hairPixels(downPaint, 0, W / 2);
                expect(n > 5000, "paint is drawn", n);
                n = differ(downPaint, downLocks, 8);
                expect(n > 1000, "paint is not the anime picture", n);
                same(g[PAINT_LARGE], g[PAINT_SMALL], "paint does not depend on the height");
                n = differ(g[PAINT_NO_BRISTLE], g[PAINT_LARGE], 8);
                expect(n > 1000, "bristle changes paint", n);
                n = differ(g[PAINT_NO_VARIETY], g[PAINT_LARGE], 2);
                expect(n > 1000, "variety changes paint", n);
                // 마른 끝은 깎기만 함: 가벼운 판 > 기본 > 더 마른 것.
                const uint32_t whole = hairPixels(g[PAINT_LIGHT], 0, W), torn = hairPixels(g[PAINT_LARGE], 0, W), drier = hairPixels(g[PAINT_DRIER], 0, W);
                expect(whole > torn + 50, "dry tips cut the light picture", whole - torn);
                expect(torn > drier + 50, "drier cuts more", torn - drier);
                same(g[PAINT_STRANDS], g[TOON_STRANDS], "paint on strands = toon");
                static const char* const paintNames[2][3] = { { "behind + front = both, covered paint", "behind the cover is a part, paint", "front of the cover is a part, paint" },
                                                              { "behind + front = both, covered light paint", "behind the cover is a part, light paint", "front of the cover is a part, light paint" } };
                for (uint32_t i = 0; i < 2; ++i) {
                    const Image* const p = &c[i ? LIGHT_BOTH : PAINT_BOTH];
                    n = differ(p[1], p[0], 2);
                    expect(n == 0, paintNames[i][0], n);
                    const uint32_t all = hairPixels(p[0], 0, W);
                    for (uint32_t k = 0; k < 2; ++k) {
                        const uint32_t some = hairPixels(p[2 + k], 0, W);
                        expect(some > 500 && some + 500 < all, paintNames[i][1 + k], some);
                    }
                }

                const Image* const e = images[SMOOTHED];
                const uint32_t lockWobble = differ(e[3], e[4], 2, 0, W / 2) + differ(e[3], e[5], 2, W / 2, W);
                expect(lockWobble <= 500, "locks beside toon strands with 4 samples, pixels off by more than 2", lockWobble);
                const uint32_t wobble = differ(e[0], e[1], 2, 0, W / 2) + differ(e[0], e[2], 2, W / 2, W);
                expect(wobble <= 500, "mixed forms with 4 samples, pixels off by more than 2", wobble);
                const uint32_t alerts = debugAlertCount() - alertsBefore;
                expect(alerts == 0, "debug alerts", alerts);
            }

            bool skipped = false, finished = false, ok = true, drawSim = false;
            uint32_t alertsBefore = 0, pending = 0, requested = 0;
            HairGroom grooms[STYLES];
            HairMaterial noLockMaterial, otherLockMaterial;
            Scene scenes[SCENES];
            Picture pictures[ROWS][MAX_GROUPS];   // 노드는 배치를 가리킴 — 배치보다 먼저 지워짐
            Image images[ROWS][MAX_GROUPS], switchedImages[2][STAGES][2];
            Read reads[ROWS * MAX_GROUPS + STAGES * 4] = {};
        };
    }

    GpuTestBlock* createHairFormBlock() { return new HairFormBlock; }
}
#endif
