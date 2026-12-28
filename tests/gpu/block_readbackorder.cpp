// readbackorder 블록: 직렬 노드의 기록 콜백 안에서 부른 읽기(Graphics::readback)가 앞서 돈 병렬 노드보다 뒤에 실행되는지 봅니다.
//   노드 ① 도장  setParallel(true) 컴퓨트 노드 — readbackorder_stamp.comp 가 저장 버퍼(uint 4)에 이번 프레임 도장을 씀
//   찍는 패스    노드 ① 이 선행, 직렬. 기록 콜백에서 그 버퍼를 Graphics::readback — 계약(yr_gfx.h)은 "그 노드의 제출 앞"이므로 앞서 돈
//                노드 ① 의 쓰기는 들어 있어야 함. 그림은 지우기만(판정은 읽은 값).
//   검사: 노드가 돈 프레임(1 부터 틀이 찍는 마지막 프레임까지, 둘 이상)의 읽기가 모두 그 프레임의 도장과 같음. 병렬 기록이 켜지지 않았으면(YR_GFX_RECORD_THREADS 없음, 직렬 백엔드)
//   직렬로 돌 뿐 같은 검사입니다 — 병렬 길은 supports(PARALLEL_RECORDING) 를 로그로 남깁니다.
//   범위 읽기: 고정·갱신 가능·쓰기 가능 버퍼(64·256 바이트, 처음 내용 있음)를 0 아닌 자리부터 읽어 그 자리의 값인지(작은 고정 버퍼의
//   시작 자리를 무시하는 d3d11 드라이버가 있음, 2026-12-28). 프레임 1 의 update 에서 한 번.
// 저장 버퍼가 없는 백엔드(GLES 3.0·WebGL2)는 만들기가 UNSUPPORTED 인지 적고 skipped 로 통과합니다.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "readbackorder_stamp_comp_yrsh.h"

#include <cstring>

namespace yr {
    namespace {
        class ReadbackOrderBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~ReadbackOrderBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                StorageBufferCreationOptions so;
                so.size = 16;
                so.writable = true;
                if (!Graphics::supports(GfxFeature::STORAGE_BUFFER)) {
                    const StorageBuffer b = Graphics::createStorageBuffer(so);
                    YR_LOG("[readbackorder] no STORAGE_BUFFER: storage buffer %s (result %u reason %u)\n", b ? "made" : "refused",
                           unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    skipped = true;
                    GpuTest::skipped("STORAGE_BUFFER");
                    target.setRecorder(this);
                    return !b && Graphics::lastResult() == GfxResult::UNSUPPORTED;
                }
                stamp = Graphics::createStorageBuffer(so);
                ShaderModuleCreationOptions sc{ readbackorder_stamp_comp_yrsh, readbackorder_stamp_comp_yrsh_size };
                shader = Graphics::createShaderModule(sc);
                ComputePipelineCreationOptions cp;
                cp.computeShader = &shader;
                pipe = shader ? Graphics::createComputePipeline(cp) : ComputePipeline();
                const StorageBuffer* sb[1] = { &stamp };
                ShaderResourceSetCreationOptions s;
                s.shader = &shader;
                s.set = 0;
                s.storageBuffers = sb;
                s.storageBufferCount = 1;
                set = pipe ? Graphics::createShaderResourceSet(s) : ShaderResourceSet();
                if (!stamp || !pipe || !set) { YR_LOG("[readbackorder] objects (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                uint32_t words[RANGE_WORDS];
                for (uint32_t i = 0; i < RANGE_WORDS; ++i) { words[i] = rangeWord(i); }
                for (uint32_t k = 0; k < RANGE_BUFFERS; ++k) {   // (고정 · 갱신 가능 · 쓰기 가능) × (64 · 256 바이트)
                    StorageBufferCreationOptions ro;
                    ro.size = rangeBytes(k);
                    ro.initialData = words;
                    ro.fixed = k % 3 != 1;
                    ro.writable = k % 3 == 2;
                    rangeBuffers[k] = Graphics::createStorageBuffer(ro);
                    if (!rangeBuffers[k]) { YR_LOG("[readbackorder] range buffer %u (result %u reason %u)\n", k, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                }
                YR_LOG("[readbackorder] PARALLEL_RECORDING %d\n", Graphics::supports(GfxFeature::PARALLEL_RECORDING) ? 1 : 0);
                stampRecorder.block = this;
                stampNode.setRecorder(&stampRecorder);
                stampNode.setParallel(true);
                target.setPredecessor(0, &stampNode);
                target.setRecorder(this);
                return true;
            }

            void update(uint32_t frame) override {
                current = frame;
                if (skipped || rangeRequested) { return; }
                const uint32_t at[RANGES][2] = { { 0, 16 }, { 4, 16 }, { 16, 12 }, { 60, 4 }, { 32, 0 } };   // 바이트 자리·크기(0 = 끝까지)
                for (uint32_t k = 0; k < RANGE_BUFFERS; ++k) {
                    for (uint32_t i = 0; i < RANGES; ++i) {
                        RangeRead& q = rangeReads[rangeRequested++];
                        q = { this, k, at[i][0], at[i][1] ? at[i][1] : rangeBytes(k) - at[i][0] };
                        Graphics::readback(rangeBuffers[k], at[i][0], at[i][1], &ReadbackOrderBlock::onRange, &q);
                    }
                }
            }

            void record(RenderPass& pass) override {
                (void)pass;
                if (skipped || current == 0) { return; }
                Graphics::readback(stamp, 0, 16, &ReadbackOrderBlock::onRead, this);   // 직렬 노드의 기록 중 — 노드 ① 뒤여야 함
                ++requested;
            }

            bool busy() const override { return received < requested || rangeReceived < rangeRequested; }

            bool passed() const override {
                if (skipped) { return true; }
                YR_LOG("[readbackorder] reads %u of %u, wrong %u\n", received, requested, wrong);
                YR_LOG("[readbackorder] ranged reads %u of %u, wrong %u\n", rangeReceived, rangeRequested, rangeWrong);
                return requested >= 2 && received == requested && wrong == 0 && rangeRequested > 0 && rangeReceived == rangeRequested && rangeWrong == 0;
            }

        private:
            static constexpr uint32_t RANGE_WORDS = 64, RANGES = 5, RANGE_BUFFERS = 6;
            struct RangeRead { ReadbackOrderBlock* self; uint32_t buffer, offset, size; };

            static uint32_t rangeBytes(uint32_t buffer) { return buffer < 3 ? 64u : RANGE_WORDS * 4; }
            static uint32_t rangeWord(uint32_t i) { return 0xA5000000u + i * 0x101u; }

            static void onRange(const ReadbackResult& r, void* user) {
                const RangeRead& q = *static_cast<RangeRead*>(user);
                ++q.self->rangeReceived;
                bool ok = r.result == GfxResult::OK && r.size == q.size;
                uint32_t first = 0;
                for (uint32_t i = 0; ok && i < q.size / 4; ++i) {
                    uint32_t v;
                    std::memcpy(&v, static_cast<const uint8_t*>(r.data) + size_t(i) * 4, 4);
                    if (i == 0) { first = v; }
                    ok = v == rangeWord(q.offset / 4 + i);
                }
                if (ok) { return; }
                ++q.self->rangeWrong;
                static const char* const names[3] = { "fixed", "updatable", "writable" };
                YR_LOG("[readbackorder] WRONG range: %s buffer of %u bytes, offset %u size %u — result %u, first word %08x want %08x\n", names[q.buffer % 3], rangeBytes(q.buffer), q.offset, q.size,
                       unsigned(r.result), first, rangeWord(q.offset / 4));
            }

            static void onRead(const ReadbackResult& r, void* user) {
                auto self = static_cast<ReadbackOrderBlock*>(user);
                const uint32_t want = self->received + 1;   // 요청 순서 = 프레임 순서(프레임 1 부터 하나씩)
                ++self->received;
                if (r.result != GfxResult::OK || r.size != 16) {
                    YR_LOG("[readbackorder] frame %u: result %u size %u\n", want, unsigned(r.result), unsigned(r.size));
                    ++self->wrong;
                    return;
                }
                uint32_t v[4];
                std::memcpy(v, r.data, 16);
                const uint32_t e[4] = { want, want * 3u + 1u, ~want, 0x5EADBAC0u };
                const bool ok = std::memcmp(v, e, 16) == 0;
                if (!ok) { ++self->wrong; }
                YR_LOG("[readbackorder] frame %u: read (%u %u %08x %08x) %s\n", want, v[0], v[1], v[2], v[3], ok ? "ok" : "WRONG");
            }

            struct StampRecorder final : ComputeRecorder {
                ReadbackOrderBlock* block = nullptr;
                void record(ComputePass& pass) override {
                    const uint32_t push[4] = { block->current, 0, 0, 0 };
                    pass.bindPipeline(block->pipe);
                    pass.bindSet(0, block->set);
                    pass.push(push, sizeof(push));
                    pass.dispatch(1);
                }
            };

            PassGraph* node = nullptr;
            bool skipped = false;
            uint32_t current = 0;
            uint32_t requested = 0, received = 0, wrong = 0;
            uint32_t rangeRequested = 0, rangeReceived = 0, rangeWrong = 0;
            RangeRead rangeReads[RANGE_BUFFERS * RANGES] = {};
            StorageBuffer stamp, rangeBuffers[RANGE_BUFFERS];
            ShaderModule shader;
            ComputePipeline pipe;
            ShaderResourceSet set;
            StampRecorder stampRecorder;
            ComputeGraph stampNode;
        };
    }

    GpuTestBlock* createReadbackOrderBlock() { return new ReadbackOrderBlock; }
}
