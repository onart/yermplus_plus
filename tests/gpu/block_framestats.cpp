// framestats 블록(프레임 통계 — yr_frame_stats.h, Context::frameStats): 메인 창에 화면 노드(지우기만)를 두고 vsync 켬으로 1.5 초,
// 끔으로 1.5 초 돌린 뒤 각 끝의 최근 1 초 값을 냅니다. 찍는 그림은 검사하지 않습니다(--frames 1 이면 됨). 창을 보이게 돌릴 것(--show —
// 숨긴 창은 표시가 막히지 않을 수 있음).
// 검사: 두 단계 모두 fps·프레임 시간 > 0, 간격 = 프레임 시간 + 대기(1/fps 와 2 % 안), vsync 켬은 대기 > 0, 끔은 켬보다 fps 가 높거나 대기가
// 절반 아래, 펜스 대기는 Vulkan·D3D12 만 값(프레임 시간 이하)이고 나머지는 음수. 웹은 vsync 를 끌 수 없어(rAF) 끔 쪽 비교를 건너뜁니다.
#include "yr_gputest.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/platform/yr_gui.h"

#include <chrono>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"

namespace yr {
    namespace {
        constexpr std::chrono::milliseconds PHASE{ 1500 };

        class FrameStatsBlock final : public GpuTestBlock {
        public:
            ~FrameStatsBlock() override {
                setVSync(Window::getMainWindow(), true);
            }

            bool setup(PassGraph& target) override {
                (void)target;
                screen = makeUnique<PresentGraph>(Window::getMainWindow());
                RenderPassCreationOptions so;
                so.color[0].clear[0] = 0.1f;
                so.color[0].clear[3] = 1.0f;
                screen->setPassOptions(so);
                setVSync(Window::getMainWindow(), true);
                phaseStart = std::chrono::steady_clock::now();
                return true;
            }

            void update(uint32_t frame) override {
                (void)frame;
                if (phase >= 2) { return; }
                const auto now = std::chrono::steady_clock::now();
                if (now - phaseStart < PHASE) { return; }
                stats[phase] = Context::frameStats();
                const FrameStats& s = stats[phase];
                YR_LOG("[framestats] vsync %-3s: %.1f fps, frame %.3f ms, wait %.3f ms, max %.3f ms, fence %.3f ms\n", phase == 0 ? "on" : "off",
                       double(s.fps), double(s.frameTime.count()) / 1e6, double(s.waitTime.count()) / 1e6, double(s.maxFrameTime.count()) / 1e6,
                       double(s.fenceWaitTime.count()) / 1e6);
                if (phase == 0) { setVSync(Window::getMainWindow(), false); }
                ++phase;
                phaseStart = now;
            }

            bool busy() const override { return phase < 2; }

            bool passed() const override {
                bool ok = phase == 2;
                for (int i = 0; i < 2 && ok; ++i) {
                    const FrameStats& s = stats[i];
                    if (!(s.fps > 0) || s.frameTime.count() <= 0 || s.maxFrameTime < s.frameTime) { YR_LOG("[framestats] phase %d: zero or bad values\n", i); ok = false; }
                    const double interval = 1e9 / double(s.fps);
                    const double sum = double(s.frameTime.count() + s.waitTime.count());
                    if (sum < interval * 0.98 || sum > interval * 1.02) { YR_LOG("[framestats] phase %d: frame + wait %.0f ns != 1/fps %.0f ns\n", i, sum, interval); ok = false; }
                }
                if (ok && stats[0].waitTime.count() <= 0) { YR_LOG("[framestats] vsync on: no wait measured\n"); ok = false; }
                // 펜스 대기: 슬롯 펜스를 기다리는 백엔드(Vulkan·D3D12)만 값(프레임 시간 이하), 나머지는 음수(재지 않음)
                const bool fenced = std::strcmp(backendName(), "vulkan") == 0 || std::strcmp(backendName(), "d3d12") == 0;
                for (int i = 0; i < 2 && ok; ++i) {
                    if ((stats[i].fenceWaitTime.count() >= 0) != fenced) { YR_LOG("[framestats] phase %d: fence wait %s expected\n", i, fenced ? "a value" : "negative"); ok = false; }
                    if (fenced && stats[i].fenceWaitTime > stats[i].frameTime) { YR_LOG("[framestats] phase %d: fence wait longer than the frame time\n", i); ok = false; }
                }
                const bool web = std::strcmp(backendName(), "webgl") == 0 || std::strcmp(backendName(), "webgpu") == 0;
                if (ok && !web && !(stats[1].fps > stats[0].fps * 1.2f || stats[1].waitTime * 2 < stats[0].waitTime)) {
                    YR_LOG("[framestats] vsync off: neither faster nor less wait than vsync on\n");
                    ok = false;
                }
                YR_LOG("[framestats] %s\n", ok ? "ok" : "FAILED");
                return ok;
            }

        private:
            UniquePtr<PresentGraph> screen;
            std::chrono::steady_clock::time_point phaseStart{};
            FrameStats stats[2]{};
            int phase = 0;
        };
    }

    GpuTestBlock* createFrameStatsBlock() { return new FrameStatsBlock; }
}
