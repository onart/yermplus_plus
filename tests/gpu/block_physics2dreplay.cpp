// physics2dreplay 블록(spec-52 PH5): 플랫포머 견본(samples/platformer/pf_game.h)을 실제 pollEvents 를 지나는 입력으로 돌려 녹화하고, 새 게임에
// 재생해 프레임마다 자세 해시가 같은지(축 9-2 결정성 — IG 재생 맞대기). 실제 입력은 처음부터 막습니다(blockRealInput).
// 1 단계(녹화, 프레임 1~N): 견본의 보기 각본(buildDemoScript — 달리기·점프·한 방향 발판 내려가기·상자 밀기)을 InputReplay 로 창에 합성 입력으로
//   넣고, 창의 녹화를 켜 두고, 게임 A 가 창 입력을 읽어 dt 16.667ms 로 나아감. 프레임마다 자세 해시를 적고 endInputFrame.
// 2 단계(재생, 프레임 N+1~2N): 녹화를 저장 → 읽기 왕복한 것을 같은 장으로 새로 놓은 게임 B 에 InputReplay 로 재생(녹화 dt 열). 프레임 N+k 의
//   해시가 녹화 프레임 k 와 같아야 합니다. 각본이 기능을 다 지났는지(점프·내려가기·달린 거리·높이)도 봅니다.
// 검사는 CPU 이고 그림은 지움 색뿐. 실패는 passed() 로(종료 코드 2).
#if defined(YR_PHYSICS2D)   // YERM_PHYSICS2D 를 끄면 블록이 없음
#include "yr_gputest.h"
#include "../../samples/platformer/pf_game.h"
#include "../../src/core/yr_asset_manager.h"
#include "../../src/core/yr_log.h"
#include "../../src/platform/yr_input_record.h"
#include "../../src/scene/yr_input_replay.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_unique_ptr.h"

namespace yr {
    namespace {
        class Physics2DReplayBlock final : public GpuTestBlock {
        public:
            ~Physics2DReplayBlock() override {
                Window& w = Window::getMainWindow();
                if (w.isValid()) {
                    w.stopInputRecording();
                    w.blockRealInput(false);
                }
                game.reset();
            }

            bool setup(PassGraph& target) override {
                (void)target;
                if (!pf::PlatformerGame::attachPack()) { return false; }
                pf::PlatformerGame::addLoaders(assets);
                game = makeUnique<pf::PlatformerGame>();
                if (!game->create(assets, nullptr, nullptr)) { YR_LOG("[physics2dreplay] game A\n"); return false; }
                pf::buildDemoScript(&script);
                frames = uint32_t(script.frameDts.size());
                if (frames < 60) { YR_LOG("[physics2dreplay] script too short\n"); return false; }
                Window& w = Window::getMainWindow();
                if (feeder.load(script, &w) != InputReplay::Result::OK) { YR_LOG("[physics2dreplay] script load\n"); return false; }
                w.blockRealInput(true);
                recording.seed = 52;
                w.startInputRecording(&recording);   // 첫 pollEvents 앞
                feeder.play();
                return true;
            }

            void update(uint32_t frame) override {
                Window& w = Window::getMainWindow();
                if (done || failed || frame == 0) { return; }
                if (frame <= frames) {
                    const uint64_t dt = script.frameDts[frame - 1];
                    game->frame(pf::readInput(w), dt);
                    hashes.pushBack(game->poseHash());
                    w.endInputFrame(dt);
                    feeder.update(dt);
                    if (frame == frames) { startReplay(w); }
                    return;
                }
                const uint32_t k = frame - frames;   // 재생 프레임(녹화 프레임 k 와 같아야 함)
                const uint64_t dt = loaded.frameDts[k - 1];
                game->frame(pf::readInput(w), dt);
                const uint64_t h = game->poseHash();
                if (h != hashes[k - 1]) {
                    const vec2 p = game->playerPosition();
                    YR_LOG("[physics2dreplay] f%u (recorded f%u) hash %016llx want %016llx, player (%.3f, %.3f)\n", frame, k, (unsigned long long)h,
                           (unsigned long long)hashes[k - 1], p.x, p.y);
                    failed = true;
                    return;
                }
                replay.update(dt);
                if (k == frames) {
                    if (!replay.finished()) { fail(frame, "replay not finished"); return; }
                    const pf::PlatformerGame::Stats& st = game->stats();
                    if (st.jumps != statsA.jumps || st.drops != statsA.drops || st.steps != statsA.steps) { fail(frame, "replay stats"); return; }
                    done = true;
                    YR_LOG("[physics2dreplay] replay matched %u frames, %u records, %llu steps, hash %016llx\n", frames, uint32_t(recording.records.size()),
                           (unsigned long long)st.steps, (unsigned long long)h);
                }
            }

            bool busy() const override { return !done && !failed; }
            bool passed() const override { return done && !failed; }

        private:
            void fail(uint32_t frame, const char* what) {
                YR_LOG("[physics2dreplay] f%u: %s\n", frame, what);
                failed = true;
            }

            void startReplay(Window& w) {
                w.stopInputRecording();
                statsA = game->stats();
                const vec2 p = game->playerPosition();
                YR_LOG("[physics2dreplay] recorded %u frames, %u records: steps %llu jumps %u drops %u, player (%.3f, %.3f), max x %.1f min y %.1f\n", frames,
                       uint32_t(recording.records.size()), (unsigned long long)statsA.steps, statsA.jumps, statsA.drops, p.x, p.y, statsA.maxX, statsA.minY);
                // 각본이 기능을 지났는지: 점프 둘(발판·상자), 한 방향 발판 내려가기 하나, 상자 쪽까지 달림, 발판 높이까지 오름
                if (w.isInputRecording() || recording.frameDts.size() != frames || recording.records.empty()) { fail(frames, "recording shape"); return; }
                if (statsA.jumps < 2 || statsA.drops < 1 || statsA.maxX < 480.0f || statsA.minY > 170.0f) { fail(frames, "script did not exercise the level"); return; }
                Array<uint8_t> bytes;
                recording.save(&bytes);
                if (loaded.load(bytes.data(), bytes.size()) != InputRecording::LoadResult::OK || loaded.seed != 52) { fail(frames, "load"); return; }
                game.reset();
                game = makeUnique<pf::PlatformerGame>();
                if (!game->create(assets, nullptr, nullptr)) { fail(frames, "game B"); return; }
                if (replay.load(loaded, &w) != InputReplay::Result::OK) { fail(frames, "replay load"); return; }
                replay.play();
            }

            AssetManager assets{ 1 };
            UniquePtr<pf::PlatformerGame> game;
            InputRecording script, recording, loaded;
            InputReplay feeder, replay;
            Array<uint64_t> hashes;
            pf::PlatformerGame::Stats statsA;
            uint32_t frames = 0;
            bool done = false, failed = false;
        };
    }

    GpuTestBlock* createPhysics2DReplayBlock() { return new Physics2DReplayBlock(); }
}
#endif
