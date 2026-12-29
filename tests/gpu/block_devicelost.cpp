// devicelost 블록(spec-62 1단계): 디바이스를 잃게 한 뒤(디버그 전용 흉내) 엔진이 알리고 회수하고, 다시 만든 디바이스에서 낡은 핸들을 거르는지 봅니다.
//   잃기 전   화면 노드 + 병렬 도장 컴퓨트 노드(readbackorder_stamp.comp) + 오프스크린 노드(왼 칸 = 초록)를 몇 프레임 돌려 노드마다 디바이스 객체를 쥐게 함.
//   잃게 함   도장 버퍼 읽기를 걸어 둔 채 detail::simulateDeviceLost — vulkan 은 보고만, d3d12 는 ID3D12Device5::RemoveDevice 로, webgpu 는 wgpuDeviceDestroy 로 진짜 잃음.
//   잃은 뒤   DeviceListener 셋이 우선순위 순으로 한 번씩, 걸어 둔 읽기는 DEVICE_LOST 로 한 번, isDeviceReady 거짓, 새로 만들기는 DEVICE_LOST,
//             화면 노드 상태 DEVICE_LOST, 엔진의 잃음 로그 한 줄.
//   되살림    detail::restoreDevice 가(비동기인 webgpu 는 뒤의 tick 에) 같은 순서로 onDeviceRestored. 새 타깃의 왼 칸은 새 파이프라인·새 세트(빨강), 가운데는 낡은 파이프라인, 오른쪽은
//             새 파이프라인 + 낡은 세트 — 뒤의 둘은 지운 색 그대로여야 함. 두 프레임 돌려도 낡은 핸들 로그는 객체마다 한 줄. 화면은 다시 READY.
// 틀이 찍는 그림(잃기 전의 마지막 프레임)은 지우기만 합니다. 흉내가 없는 빌드(NDEBUG)·백엔드는 notImplemented 로 통과합니다.
#include "yr_gputest.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_device_lost.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/platform/yr_gui.h"
#include "readbackorder_stamp_comp_yrsh.h"
#include "setdisturb_a_frag_yrsh.h"
#include "subpass_full_vert_yrsh.h"

#include <atomic>
#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t SIZE = 24, CELL = SIZE / 3;
        constexpr uint32_t RED = 0xFF0000FFu, GREEN = 0xFF00FF00u, CLEARED = 0xFFFF0000u;   // 작은 끝: 낮은 바이트가 r
        constexpr uint32_t LOSE_AT = 6;      // 틀이 찍기를 끝내고(--frames 3) 그 읽기도 받은 뒤
        constexpr Duration WAIT_LIMIT = Duration::s(5);   // 알림을 기다리는 한도. 화면 노드가 없어 tick 이 헛돌므로 tick 수가 아니라 시각으로

        std::atomic<uint32_t> g_lostLines{ 0 }, g_staleLines{ 0 };
        LogSink g_previousSink = nullptr;
        void* g_previousUser = nullptr;

        void countLines(LogLevel level, const char* line, size_t length, void* user) {
            (void)user;
            if (std::strstr(line, "Graphics device lost:")) { g_lostLines.fetch_add(1, std::memory_order_relaxed); }
            if (std::strstr(line, "handle belongs to a lost graphics device")) { g_staleLines.fetch_add(1, std::memory_order_relaxed); }
            if (g_previousSink) { g_previousSink(level, line, length, g_previousUser); }
        }

        class DeviceLostBlock final : public GpuTestBlock {
            struct Listener final : DeviceListener {
                Listener(DeviceLostBlock* b, char n, int priority) : DeviceListener(priority), block(b), name(n) {}
                void onDeviceLost() override { block->note(block->lostOrder, name); }
                void onDeviceRestored() override { block->note(block->restoredOrder, name); }
                DeviceLostBlock* block;
                char name;
            };

            /// 디바이스 하나에서 만든 것 한 벌(잃기 전 것 old, 되살린 뒤 것 fresh)
            struct Objects {
                StorageBuffer stamp, color;
                ShaderModule comp, vert, frag;
                ComputePipeline compPipe;
                ShaderResourceSet compSet, set;
                Pipeline pipe;
                RenderPass pass;
                CopyTarget copy;
            };

            struct StampRecorder final : ComputeRecorder {
                DeviceLostBlock* block = nullptr;
                void record(ComputePass& pass) override {
                    const uint32_t push[4] = { block->ticks, 0, 0, 0 };
                    pass.bindPipeline(block->current->compPipe);
                    pass.bindSet(0, block->current->compSet);
                    pass.push(push, sizeof(push));
                    pass.dispatch(1);
                }
            };

            struct CellRecorder final : PassRecorder {
                DeviceLostBlock* block = nullptr;
                static void cell(RenderPass& pass, uint32_t i, const Pipeline& pipe, const ShaderResourceSet& set) {
                    const int32_t push[4] = { 0, 0, 0, 0 };
                    pass.setScissor(int32_t(i * CELL), 0, CELL, SIZE);
                    pass.bindPipeline(pipe);
                    pass.bindSet(0, set);
                    if (pipe) { pass.push(push, sizeof(push)); }
                    pass.draw(nullptr, 0, 3);
                }
                void record(RenderPass& pass) override {
                    cell(pass, 0, block->current->pipe, block->current->set);
                    if (block->current != &block->fresh) { return; }
                    cell(pass, 1, block->old.pipe, block->fresh.set);
                    cell(pass, 2, block->fresh.pipe, block->old.set);
                }
            };

        public:
            ~DeviceLostBlock() override {
                if (sinkSet) { setLogSink(g_previousSink, g_previousUser); }
            }

            bool setup(PassGraph& target) override {
                (void)target;
#ifdef NDEBUG
                GpuTest::notImplemented("device loss simulation (debug builds only)");
                step = Step::DONE;
                return true;
#else
                if (!Graphics::supports(GfxFeature::STORAGE_BUFFER)) {
                    GpuTest::skipped("STORAGE_BUFFER");
                    step = Step::DONE;
                    return true;
                }
                g_lostLines.store(0);
                g_staleLines.store(0);
                g_previousSink = setLogSink(countLines, nullptr, &g_previousUser);
                sinkSet = true;
                // 만든 순서와 다른 우선순위: a(-5) → b(3, 먼저 만듦) → c(3)
                listeners[0].reset(new Listener(this, 'b', 3));
                listeners[1].reset(new Listener(this, 'a', -5));
                listeners[2].reset(new Listener(this, 'c', 3));
                if (!create(old, GREEN)) { return false; }
                current = &old;
                stampRecorder.block = this;
                cellRecorder.block = this;
                stampNode.setRecorder(&stampRecorder);
                stampNode.setParallel(true);
                cells.reset(new PassGraph(old.pass));
                cells->setRecorder(&cellRecorder);
                cells->setPredecessor(0, &stampNode);
                screen.reset(new PresentGraph(Window::getMainWindow()));
                return true;
#endif
            }

            void update(uint32_t frame) override {
#ifdef NDEBUG
                (void)frame;
#else
                ++ticks;
                switch (step) {
                    case Step::BEFORE:
                        if (frame < LOSE_AT || !captured) { cells->run(uint64_t(Context::frameSN)); return; }
                        expect(screen->surfaceStatus() == SurfaceStatus::READY, "the screen was ready before the loss");
                        cells->run(uint64_t(Context::frameSN));
                        Graphics::readback(old.stamp, 0, 16, &DeviceLostBlock::onPending, this);
                        if (!detail::simulateDeviceLost()) {
                            GpuTest::notImplemented("device loss simulation");
                            step = Step::DONE;
                            return;
                        }
                        step = Step::LOSING;
                        waited = 0;
                        waitStart = TimePoint::now();
                        return;
                    case Step::LOSING:
                        if (!lostOrder[0]) {
                            if (TimePoint::now() - waitStart > WAIT_LIMIT) { expect(false, "onDeviceLost arrived"); step = Step::DONE; }
                            return;
                        }
                        expect(std::strcmp(lostOrder, "abc") == 0, "onDeviceLost once each, in priority order");
                        expect(pendingReads == 1 && pendingResult == GfxResult::DEVICE_LOST, "the pending readback ended once with DEVICE_LOST");
                        expect(!Graphics::isDeviceReady(), "isDeviceReady is false after the loss");
                        {
                            StorageBufferCreationOptions so;
                            so.size = 16;
                            const StorageBuffer b = Graphics::createStorageBuffer(so);
                            expect(!b && Graphics::lastResult() == GfxResult::DEVICE_LOST, "creation fails with DEVICE_LOST");
                        }
                        step = Step::LOST;
                        waited = 0;
                        return;
                    case Step::LOST:
                        if (++waited < 4) { return; }   // 디바이스 없이 몇 tick 도는지(화면 노드도 함께)
                        expect(screen->surfaceStatus() == SurfaceStatus::DEVICE_LOST, "the screen node reports DEVICE_LOST");
                        expect(g_lostLines.load() == 1, "one log line for the loss");
                        expect(std::strcmp(lostOrder, "abc") == 0, "no second onDeviceLost");
                        if (detail::restoreDevice() == detail::DeviceRecreate::FAILED) { expect(false, "restoreDevice"); step = Step::DONE; return; }
                        step = Step::RESTORING;
                        waitStart = TimePoint::now();
                        [[fallthrough]];
                    case Step::RESTORING:   // PENDING 이면 뒤의 tick 에 엔진이 이어서 끝냄
                        if (!restoredOrder[0] && TimePoint::now() - waitStart <= WAIT_LIMIT) { return; }
                        expect(std::strcmp(restoredOrder, "abc") == 0, "onDeviceRestored once each, in priority order");
                        expect(Graphics::isDeviceReady(), "isDeviceReady is true after the restore");
                        if (!create(fresh, RED)) { expect(false, "creation on the new device"); step = Step::DONE; return; }
                        current = &fresh;
                        cells->setPass(fresh.pass);
                        step = Step::RESTORED;
                        waited = 0;
                        return;
                    case Step::RESTORED:
                        ++waited;
                        if (waited <= 2) {
                            if (waited == 2) { cells->copyColorAfter(0, fresh.copy); }
                            cells->run(uint64_t(Context::frameSN));
                            if (waited == 2) { Graphics::readback(fresh.copy, &DeviceLostBlock::onCells, this); }
                            return;
                        }
                        if (!cellsRead || waited < 6) { return; }
                        expect(g_staleLines.load() == 2, "one log line for each stale handle");
                        expect(g_lostLines.load() == 1, "no loss reported on the new device");
                        expect(screen->surfaceStatus() == SurfaceStatus::READY, "the screen is ready again");
                        step = Step::DONE;
                        return;
                    case Step::DONE:
                        return;
                }
#endif
            }

            bool check(uint32_t frame, const ReadbackResult& color) override {
                (void)frame;
                (void)color;
                captured = true;
                return true;
            }

            bool busy() const override { return step != Step::DONE; }

            bool passed() const override {
                YR_LOG("[devicelost] checks %u, failed %u\n", checks, failed);
                return failed == 0;
            }

        private:
            enum class Step : uint8_t { BEFORE, LOSING, LOST, RESTORING, RESTORED, DONE };

            void note(char* order, char name) {
                const size_t n = std::strlen(order);
                if (n + 1 < sizeof(lostOrder)) { order[n] = name; }
            }

            void expect(bool ok, const char* what) {
                ++checks;
                if (!ok) { ++failed; }
                YR_LOG("[devicelost] %s: %s\n", ok ? "ok" : "FAILED", what);
            }

            static void onPending(const ReadbackResult& r, void* user) {
                auto self = static_cast<DeviceLostBlock*>(user);
                ++self->pendingReads;
                self->pendingResult = r.result;
            }

            static void onCells(const ReadbackResult& r, void* user) {
                auto self = static_cast<DeviceLostBlock*>(user);
                self->cellsRead = true;
                if (r.result != GfxResult::OK || r.size != SIZE * SIZE * 4) {
                    YR_LOG("[devicelost] cells: result %u size %u\n", unsigned(r.result), unsigned(r.size));
                    self->expect(false, "reading the cells");
                    return;
                }
                const uint32_t want[3] = { RED, CLEARED, CLEARED };
                uint32_t wrong[3]{};
                for (uint32_t y = 0; y < SIZE; ++y) {
                    for (uint32_t x = 0; x < SIZE; ++x) {
                        uint32_t c;
                        std::memcpy(&c, static_cast<const uint8_t*>(r.data) + (y * SIZE + x) * 4, 4);
                        if (c != want[x / CELL]) { ++wrong[x / CELL]; }
                    }
                }
                YR_LOG("[devicelost] wrong pixels %u %u %u\n", wrong[0], wrong[1], wrong[2]);
                self->expect(wrong[0] == 0, "new handles draw on the new device");
                self->expect(wrong[1] == 0, "a stale pipeline draws nothing");
                self->expect(wrong[2] == 0, "a stale set draws nothing");
            }

            bool create(Objects& o, uint32_t color) {
                StorageBufferCreationOptions so;
                so.size = 16;
                so.writable = true;
                o.stamp = Graphics::createStorageBuffer(so);
                const uint32_t colors[4] = { color, 0, 0, 0 };
                so.writable = false;
                so.initialData = colors;
                o.color = Graphics::createStorageBuffer(so);
                ShaderModuleCreationOptions co{ readbackorder_stamp_comp_yrsh, readbackorder_stamp_comp_yrsh_size };
                ShaderModuleCreationOptions vo{ subpass_full_vert_yrsh, subpass_full_vert_yrsh_size };
                ShaderModuleCreationOptions fo{ setdisturb_a_frag_yrsh, setdisturb_a_frag_yrsh_size };
                o.comp = Graphics::createShaderModule(co);
                o.vert = Graphics::createShaderModule(vo);
                o.frag = Graphics::createShaderModule(fo);
                RenderPassCreationOptions ro;
                ro.width = SIZE;
                ro.height = SIZE;
                ro.color[0].format = TextureFormat::RGBA8_UNORM;
                ro.color[0].copySource = true;
                ro.color[0].clear[2] = 1.0f;   // CLEARED
                ro.color[0].clear[3] = 1.0f;
                o.pass = Graphics::createRenderPass(ro);
                if (!o.stamp || !o.color || !o.comp || !o.vert || !o.frag || !o.pass) { return report("buffers, shaders, pass"); }
                ComputePipelineCreationOptions cp;
                cp.computeShader = &o.comp;
                o.compPipe = Graphics::createComputePipeline(cp);
                PipelineCreationOptions po;
                po.vertexShader = &o.vert;
                po.fragmentShader = &o.frag;
                po.cullMode = Culling::NONE;
                po.targets = o.pass.targetLayout();
                o.pipe = Graphics::createPipeline(po);
                const StorageBuffer* stamp[1] = { &o.stamp };
                const StorageBuffer* cell[1] = { &o.color };
                ShaderResourceSetCreationOptions s;
                s.set = 0;
                s.storageBufferCount = 1;
                s.shader = &o.comp;
                s.storageBuffers = stamp;
                o.compSet = Graphics::createShaderResourceSet(s);
                s.shader = &o.frag;
                s.storageBuffers = cell;
                o.set = Graphics::createShaderResourceSet(s);
                o.copy = Graphics::createColorCopyTarget(o.pass, 0, CopyTargetKind::BUFFER);
                if (!o.compPipe || !o.pipe || !o.compSet || !o.set || !o.copy) { return report("pipelines, sets, copy target"); }
                return true;
            }

            static bool report(const char* what) {
                YR_LOG("[devicelost] %s (result %u reason %u)\n", what, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                return false;
            }

            Step step = Step::BEFORE;
            TimePoint waitStart;
            uint32_t ticks = 0, waited = 0;
            uint32_t checks = 0, failed = 0;
            uint32_t pendingReads = 0;
            GfxResult pendingResult = GfxResult::OK;
            bool captured = false;   // 틀이 찍은 그림이 왔음 — 그 전에 잃으면 그 읽기도 DEVICE_LOST 라 틀이 실패로 봄
            bool cellsRead = false;
            bool sinkSet = false;
            char lostOrder[8]{}, restoredOrder[8]{};
            Objects old, fresh;
            Objects* current = nullptr;
            StampRecorder stampRecorder;
            CellRecorder cellRecorder;
            ComputeGraph stampNode;
            UniquePtr<PassGraph> cells;
            UniquePtr<PresentGraph> screen;
            UniquePtr<Listener> listeners[3];
        };
    }

    GpuTestBlock* createDeviceLostBlock() { return new DeviceLostBlock; }
}
