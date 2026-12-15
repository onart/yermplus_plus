// safearea 블록(spec-35 SA): Window::getSafeArea 를 프레임마다 질의해 자기 검사합니다. 그림은 지우기 색뿐입니다.
//   PC·웹    안전 영역 == (0, 0, getSize) — 창 전체.
//   android  창 안(0 <= x, x + w <= 창 너비, y 도 같음)이고 비지 않음. 값은 처음과 바뀔 때 로그로 남깁니다(기기·방향마다 다름).
//   소프트 키보드 높이(getSoftKeyboardHeight, E6)는 키보드를 띄우지 않으므로 어디서나 0.
//   창 크기가 0 인 프레임(표면 없음)은 안전 영역도 모두 0 이어야 합니다.
//   android 는 표면이 첫 프레임보다 늦게 붙을 수 있어, 크기가 있는 프레임을 한 번 볼 때까지 busy 로 기다립니다(첫 update 부터 3 초까지 — 표면이 없으면 vsync 없이 빨리 돌아 횟수로는 못 잼).
//   끝내 표면이 없으면(화면 꺼짐·잠김) 크기 있는 길을 못 본 것이라 GpuTest::skipped("SURFACE") 로 알립니다.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_time.h"

namespace yr {
    namespace {
        class SafeAreaBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~SafeAreaBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                o.color[0].clear[0] = 0.2f;
                o.color[0].clear[1] = 0.4f;
                o.color[0].clear[2] = 0.6f;
                o.color[0].clear[3] = 1.0f;
                return o;
            }

            bool setup(PassGraph& target) override {
                node = &target;
                target.setRecorder(this);
                return true;
            }

            void record(RenderPass& pass) override { (void)pass; }

            void update(uint32_t frame) override {
                Window& w = Window::getMainWindow();
                int ww = 0, wh = 0, x = -1, y = -1, sw = -1, sh = -1;
                w.getSize(&ww, &wh);
                w.getSafeArea(&x, &y, &sw, &sh);
                if (x != lastX || y != lastY || sw != lastW || sh != lastH || ww != lastWW || wh != lastWH) {
                    YR_LOG("[safearea] frame %u window %dx%d safe %d,%d %dx%d\n", frame, ww, wh, x, y, sw, sh);
                    lastX = x; lastY = y; lastW = sw; lastH = sh; lastWW = ww; lastWH = wh;
                }
                bool good = true;
                if (ww <= 0 || wh <= 0) {
                    good = x == 0 && y == 0 && sw == 0 && sh == 0;
                }
                else {
                    sized = true;
#if defined(YR_PLATFORM_ANDROID)
                    good = x >= 0 && y >= 0 && sw > 0 && sh > 0 && x + sw <= ww && y + sh <= wh;
#else
                    good = x == 0 && y == 0 && sw == ww && sh == wh;
#endif
                }
                if (!good) {
                    YR_LOG("[safearea] FAIL frame %u: window %dx%d safe %d,%d %dx%d\n", frame, ww, wh, x, y, sw, sh);
                    ok = false;
                }
                // 소프트 키보드 높이(E6): 키보드를 띄우지 않으므로 어디서나 0(android 는 IME insets 가 0, 그 밖은 늘 0).
                const int kb = w.getSoftKeyboardHeight();
                if (kb != 0) {
                    YR_LOG("[safearea] FAIL frame %u: soft keyboard height %d without keyboard\n", frame, kb);
                    ok = false;
                }
                if (checked == 0) { started = TimePoint::now(); }
                ++checked;
                if (!sized && !waitOver && TimePoint::now() - started >= WAIT_LIMIT) {
                    waitOver = true;
                    YR_LOG("[safearea] no surface in %u updates (3 s): sized path not checked\n", checked);
                    GpuTest::skipped("SURFACE");
                }
            }

            bool busy() const override { return !sized && !waitOver; }

            bool passed() const override {
                if (checked == 0) { YR_LOG("[safearea] FAIL: no frame checked\n"); return false; }
                return ok;
            }

        private:
            PassGraph* node = nullptr;
            int lastX = -2, lastY = -2, lastW = -2, lastH = -2, lastWW = -2, lastWH = -2;
            static constexpr Duration WAIT_LIMIT = Duration::s(3);
            TimePoint started;
            uint32_t checked = 0;
            bool sized = false;
            bool waitOver = false;
            bool ok = true;
        };
    }

    GpuTestBlock* createSafeAreaBlock() { return new SafeAreaBlock; }
}
