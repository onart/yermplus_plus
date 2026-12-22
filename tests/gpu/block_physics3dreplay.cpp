// physics3dreplay 블록(spec-59 PJ5): 3D 방 견본(samples/room3d/r3_game.h)을 실제 pollEvents 를 지나는 입력으로 돌려 녹화하고, 새 게임에
// 재생해 프레임마다 자세 해시가 같은지(축 10 결정성 — IG 재생 맞대기). 실제 입력은 처음부터 막습니다(blockRealInput).
// 1 단계(녹화, 프레임 1~N): 견본의 보기 각본(buildDemoScript — 한 방향 발판 올라서기·내려가기·상자 밀기·경사로·센서 구역·계단·오르내리는 발판)을
//   InputReplay 로 창에 합성 입력으로 넣고, 창의 녹화를 켜 두고, 게임 A 가 창 입력을 읽어 dt 16.667ms 로 나아감. 프레임마다 자세 해시를 적고 endInputFrame.
// 2 단계(재생, 프레임 N+1~2N): 녹화를 저장 → 읽기 왕복한 것을 같은 장으로 새로 놓은 게임 B 에 InputReplay 로 재생(녹화 dt 열). 프레임 N+k 의
//   해시가 녹화 프레임 k 와 같아야 합니다. 마지막 해시는 모든 플랫폼 공통 값(EXPECTED_HASH)과도 같아야 합니다. 각본이 기능을 다 지났는지(점프·내려가기·센서·오른 높이·민 상자)도 봅니다.
// 장의 머티리얼을 만들려고 Lit 파이프라인만 만들고, 씬은 없습니다(그리지 않음 — 그림은 지움 색뿐). 검사는 CPU, 실패는 passed() 로(종료 코드 2).
#if defined(YR_PHYSICS3D)   // YERM_PHYSICS3D 를 끄면 블록이 없음
#include "yr_gputest.h"
#include "../../samples/room3d/r3_game.h"
#include "../../src/core/yr_asset_manager.h"
#include "../../src/core/yr_log.h"
#include "../../src/platform/yr_input_record.h"
#include "../../src/scene/yr_input_replay.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_unique_ptr.h"

namespace yr {
    namespace {
        class Physics3DReplayBlock final : public GpuTestBlock {
        public:
            ~Physics3DReplayBlock() override {
                Window& w = Window::getMainWindow();
                if (w.isValid()) {
                    w.stopInputRecording();
                    w.blockRealInput(false);
                }
                game.reset();
            }

            bool setup(PassGraph& target) override {
                (void)target;
                if (!lit.create(LitOutput::TONEMAPPED)) { YR_LOG("[physics3dreplay] LitPipeline (%u)\n", unsigned(Graphics::lastResult())); return false; }
                if (!r3::RoomGame::attachPack()) { return false; }
                r3::RoomGame::addLoaders(assets, &lit);
                game = makeUnique<r3::RoomGame>();
                if (!game->create(assets, nullptr, nullptr)) { YR_LOG("[physics3dreplay] game A\n"); return false; }
                r3::buildDemoScript(&script);
                frames = uint32_t(script.frameDts.size());
                if (frames < 60) { YR_LOG("[physics3dreplay] script too short\n"); return false; }
                Window& w = Window::getMainWindow();
                if (feeder.load(script, &w) != InputReplay::Result::OK) { YR_LOG("[physics3dreplay] script load\n"); return false; }
                w.blockRealInput(true);
                recording.seed = 59;
                w.startInputRecording(&recording);   // 첫 pollEvents 앞
                feeder.play();
                return true;
            }

            void update(uint32_t frame) override {
                Window& w = Window::getMainWindow();
                if (done || failed || frame == 0) { return; }
                if (frame <= frames) {
                    const uint64_t dt = script.frameDts[frame - 1];
                    game->frame(r3::readInput(w), dt);
                    hashes.pushBack(game->poseHash());
                    w.endInputFrame(dt);
                    feeder.update(dt);
                    if (frame == frames) { startReplay(w); }
                    return;
                }
                const uint32_t k = frame - frames;   // 재생 프레임(녹화 프레임 k 와 같아야 함)
                const uint64_t dt = loaded.frameDts[k - 1];
                game->frame(r3::readInput(w), dt);
                const uint64_t h = game->poseHash();
                if (h != hashes[k - 1]) {
                    const vec3 p = game->playerPosition();
                    YR_LOG("[physics3dreplay] f%u (recorded f%u) hash %016llx want %016llx, player (%.3f, %.3f, %.3f)\n", frame, k, (unsigned long long)h,
                           (unsigned long long)hashes[k - 1], p.x, p.y, p.z);
                    failed = true;
                    return;
                }
                replay.update(dt);
                if (k == frames) {
                    if (!replay.finished()) { fail(frame, "replay not finished"); return; }
                    const r3::RoomGame::Stats& st = game->stats();
                    if (st.jumps != statsA.jumps || st.drops != statsA.drops || st.sensors != statsA.sensors || st.steps != statsA.steps) {
                        fail(frame, "replay stats");
                        return;
                    }
                    // 플랫폼 사이 결정성(축 10): 재생은 같은 기기 안만 보므로 모든 플랫폼 공통 해시와도 맞댐
                    if (h != EXPECTED_HASH) {
                        YR_LOG("[physics3dreplay] final hash %016llx, expected %016llx on every platform (room, script or Jolt changed? update EXPECTED_HASH)\n",
                               (unsigned long long)h, (unsigned long long)EXPECTED_HASH);
                        fail(frame, "cross platform hash");
                        return;
                    }
                    done = true;
                    YR_LOG("[physics3dreplay] replay matched %u frames, %u records, %llu steps, hash %016llx\n", frames, uint32_t(recording.records.size()),
                           (unsigned long long)st.steps, (unsigned long long)h);
                }
            }

            bool busy() const override { return !done && !failed; }
            bool passed() const override { return done && !failed; }

        private:
            /// 각본 끝의 자세 해시. win(MSVC x64)·웹(wasm)·S23(arm64)이 같음(2026-12-22). 방·각본·Jolt 를 바꾸면 한 플랫폼 값으로 갈고 나머지에서 확인.
            static constexpr uint64_t EXPECTED_HASH = 0xFF217ED2AF2FFBD5ull;

            void fail(uint32_t frame, const char* what) {
                YR_LOG("[physics3dreplay] f%u: %s\n", frame, what);
                failed = true;
            }

            void startReplay(Window& w) {
                w.stopInputRecording();
                statsA = game->stats();
                const vec3 p = game->playerPosition();
                YR_LOG("[physics3dreplay] recorded %u frames, %u records: steps %llu jumps %u drops %u sensors %u, player (%.3f, %.3f, %.3f), max y %.2f, crate moved %.2f\n",
                       frames, uint32_t(recording.records.size()), (unsigned long long)statsA.steps, statsA.jumps, statsA.drops, statsA.sensors, p.x, p.y, p.z,
                       statsA.maxY, statsA.crateMoved);
                // 각본이 기능을 지났는지: 점프 하나 이상(한 방향 발판), 내려가기 하나, 센서 구역, 위 단(2 m)까지 오름, 상자를 밂, 오르내리는 발판에 탐(z)
                if (w.isInputRecording() || recording.frameDts.size() != frames || recording.records.empty()) { fail(frames, "recording shape"); return; }
                if (statsA.jumps < 1 || statsA.drops < 1 || statsA.sensors < 1 || statsA.maxY < 1.9f || statsA.crateMoved < 0.3f || p.z < 7.0f) {
                    fail(frames, "script did not exercise the room");
                    return;
                }
                Array<uint8_t> bytes;
                recording.save(&bytes);
                if (loaded.load(bytes.data(), bytes.size()) != InputRecording::LoadResult::OK || loaded.seed != 59) { fail(frames, "load"); return; }
                game.reset();
                game = makeUnique<r3::RoomGame>();
                if (!game->create(assets, nullptr, nullptr)) { fail(frames, "game B"); return; }
                if (replay.load(loaded, &w) != InputReplay::Result::OK) { fail(frames, "replay load"); return; }
                replay.play();
            }

            LitPipeline lit;   // 머티리얼이 쓰는 파이프라인(게임보다 먼저 만들고 늦게 사라짐)
            AssetManager assets{ 1 };
            UniquePtr<r3::RoomGame> game;
            InputRecording script, recording, loaded;
            InputReplay feeder, replay;
            Array<uint64_t> hashes;
            r3::RoomGame::Stats statsA;
            uint32_t frames = 0;
            bool done = false, failed = false;
        };
    }

    GpuTestBlock* createPhysics3DReplayBlock() { return new Physics3DReplayBlock(); }
}
#endif
