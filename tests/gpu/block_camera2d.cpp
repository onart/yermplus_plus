// camera2d 블록(spec-31 OS1e): CameraRig2D 가 View2D 카메라를 움직이고, 프레임마다 그때 카메라 값으로 CPU 기준과 비교합니다.
// 장면: 월드 (0, 0)–(1200, 800) 에 40×40 칸 30×20(색은 칸 번호의 식, SpriteBatch 하나, SOLID). 지움 (32, 64, 96, 255)/255.
// 카메라(스택 객체, 프레임마다 손으로 update(1/60 초) — 결정적):
//   화면 640×360, 데드존 반 크기 (30, 20), 반감기 0.05 초, 확대 1 → 2(같은 반감기), 경계 = 월드 사각형, 픽셀 맞춤 켬.
//   대상: 점 (780 + 60 f, 520 + 40 f)(프레임 f) — 뒤 프레임에서 경계 밖으로 나가 제한이 걸림(가운데가 경계 안쪽 끝에 멈춤).
//   프레임 5 에 addShake(0.8)(시드 42, 최대 자리 (8, 6), 최대 각 0.08, 6 Hz, 초당 0.5) — 회전이 생기고 경계 밖이 보일 수 있음.
// 컴포넌트: Manager<CameraRig2D, 0, 0, Reap::MarkOnly>(실제 dt 로 돎)는 반감기 0·흔들기 없음으로 점 (77, 55) 를 따라가 dt 와 무관하게
//   가운데 (77, 55)·왼쪽 위 (27, 5) 이고 시간이 흐르는지(Manager 가 부르는지)를 봅니다.
// 검사: 모든 픽셀(화면 점 → 월드 = 왼쪽 위 + R(각) × s / 확대 → 칸 색, 칸 경계 0.02 픽셀 안은 뺌, 성분 차 0), 카메라 상태.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_generic_update.h"
#include "../../src/scene/yr_camera_rig2d.h"
#include "../../src/scene/yr_sprite.h"

#include "../../src/core/yr_algorithm.h"
#include <cmath>
#include <cstdio>
#include "../../src/core/yr_array.h"

namespace yr {
    namespace {
        using CameraRigs = Manager<CameraRig2D, 0, 0, Reap::MarkOnly>;

        void cellColor(int i, int j, uint32_t rgb[3]) {
            rgb[0] = uint32_t((i * 37 + j * 11) * 5) & 255u;
            rgb[1] = uint32_t((i * 13 + j * 29) * 3) & 255u;
            rgb[2] = uint32_t((i * 7 + j * 17) * 9 + 40) & 255u;
        }

        class Camera2DBlock final : public GpuTestBlock {
        public:
            static constexpr int TOLERANCE = 0;
            static constexpr int CELLS_X = 30, CELLS_Y = 20;
            static constexpr float CELL = 40.0f;
            static constexpr uint64_t DT = 16666667ull;
            static constexpr uint32_t MAX_FRAMES = 64;

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions po;
                po.color[0].format = TextureFormat::RGBA8_UNORM;
                po.color[0].clear[0] = 32.0f / 255.0f; po.color[0].clear[1] = 64.0f / 255.0f; po.color[0].clear[2] = 96.0f / 255.0f; po.color[0].clear[3] = 1.0f;
                return po;
            }

            ~Camera2DBlock() override {
                if (target) { view.removeTarget(target); }
                entity.destroy();
            }

            bool setup(PassGraph& node) override {
                target = &node;
                if (!pipe.create() || !mat.create(pipe, SpriteMode::SOLID)) { std::printf("[camera2d] pipeline\n"); return false; }
                Array<Sprite> cells;
                for (int j = 0; j < CELLS_Y; ++j) {
                    for (int i = 0; i < CELLS_X; ++i) {
                        Sprite s;
                        s.position = vec2(float(i) * CELL, float(j) * CELL);
                        s.size = vec2(CELL, CELL);
                        uint32_t rgb[3];
                        cellColor(i, j, rgb);
                        s.color = rgb[0] | (rgb[1] << 8) | (rgb[2] << 16) | 0xFF000000u;
                        cells.pushBack(s);
                    }
                }
                if (!batch.update(cells.data(), uint32_t(cells.size()))) { std::printf("[camera2d] batch\n"); return false; }
                batch.apply(&item);
                item.setMaterial(&mat);
                if (!scene.add(&item)) { std::printf("[camera2d] scene add\n"); return false; }

                rig.setViewSize(vec2(640, 360));
                rig.setDeadZone(vec2(30, 20));
                rig.setBounds(AABB2D(vec2(0, 0), vec2(float(CELLS_X) * CELL, float(CELLS_Y) * CELL)));
                rig.setShake(vec2(8, 6), 0.08f, 6.0f, 0.5f, 42u);
                rig.setPixelSnap(true);
                rig.follow(targetAt(0));
                rig.snap();
                rig.setHalfLife(0.05f);
                rig.setZoom(2.0f);
                view.camera.attachTo(&rig.transform);

                comp = entity.addComponent<CameraRigs>().operator->();
                if (!comp) { std::printf("[camera2d] component\n"); return false; }
                comp->setViewSize(vec2(100, 100));
                comp->follow(vec2(77, 55));

                if (!view.addScene(&scene) || !view.addTarget(&node, 0, &pipe.pass(), 1)) { std::printf("[camera2d] view\n"); return false; }
                return true;
            }

            void update(uint32_t frame) override {
                if (frame >= MAX_FRAMES || frame <= lastFrame) { return; }   // 기다리는 tick 은 장면을 바꾸지 않음
                lastFrame = frame;
                if (frame == 5) { rig.addShake(0.8f); }
                rig.follow(targetAt(frame));
                rig.update(DT);
                topLeft[frame] = rig.getTopLeft();
                angle[frame] = rig.getShakeAngle();
                zoom[frame] = rig.getZoom();
                // 경계 제한: 가운데가 경계 안쪽 끝(월드 끝 − 보이는 반 넓이) — x 는 프레임 8 부터, y 는 프레임 10 에(vulkan 첫 실행으로 확인한 차례).
                if (frame >= 8) {
                    const float mx = float(CELLS_X) * CELL - 320.0f / rig.getZoom(), my = float(CELLS_Y) * CELL - 180.0f / rig.getZoom();
                    if (std::fabs(rig.getCenter().x - mx) > 1e-3f || (frame >= 10 && std::fabs(rig.getCenter().y - my) > 1e-3f)) {
                        std::printf("[camera2d] f%u not clamped: center (%.4f, %.4f), limit (%.4f, %.4f)\n", frame, rig.getCenter().x, rig.getCenter().y, mx, my);
                        notClamped = true;
                    }
                }
                if (frame == 3 || frame == 8 || frame == 10) {
                    std::printf("[camera2d] f%u center (%.3f, %.3f) zoom %.4f trauma %.3f shake (%.3f, %.3f) %.4f topLeft (%.3f, %.3f)\n", frame,
                                rig.getCenter().x, rig.getCenter().y, rig.getZoom(), rig.getTrauma(), rig.getShakeOffset().x, rig.getShakeOffset().y,
                                rig.getShakeAngle(), topLeft[frame].x, topLeft[frame].y);
                }
            }

            bool check(uint32_t frame, const ReadbackResult& img) override {
                if (img.format != TextureFormat::RGBA8_UNORM) { std::printf("[camera2d] unexpected format %u\n", unsigned(img.format)); return false; }
                if (frame >= MAX_FRAMES) { std::printf("[camera2d] frame %u out of range\n", frame); return false; }
                const bool compOk = comp && comp->getTime() > 0 && std::fabs(comp->getCenter().x - 77) < 1e-4f && std::fabs(comp->getCenter().y - 55) < 1e-4f &&
                                    std::fabs(comp->getTopLeft().x - 27) < 1e-4f && std::fabs(comp->getTopLeft().y - 5) < 1e-4f;
                // 경계 제한(흔들기 전 가운데)이 걸렸는가: 뒤 프레임의 목표는 경계 안쪽 끝.
                const uint32_t W = img.width, H = img.height;
                const uint8_t* pix = static_cast<const uint8_t*>(img.data);
                const vec2 tl = topLeft[frame];
                const float z = zoom[frame], ca = std::cos(angle[frame]), sa = std::sin(angle[frame]);
                int checked = 0, skipped = 0, over = 0, maxDiff = 0, wx = -1, wy = -1, covered = 0;
                for (uint32_t py = 0; py < H; ++py) {
                    for (uint32_t px = 0; px < W; ++px) {
                        const float sx = (float(px) + 0.5f) / z, sy = (float(py) + 0.5f) / z;
                        const float x = tl.x + ca * sx - sa * sy, y = tl.y + sa * sx + ca * sy;
                        const float gx = x / CELL, gy = y / CELL;
                        const float fx = gx - std::floor(gx), fy = gy - std::floor(gy);
                        if (yr::min(fx, 1 - fx) * CELL * z < 0.02f || yr::min(fy, 1 - fy) * CELL * z < 0.02f) { ++skipped; continue; }
                        const int i = int(std::floor(gx)), j = int(std::floor(gy));
                        uint32_t want[4] = { 32, 64, 96, 255 };
                        if (i >= 0 && i < CELLS_X && j >= 0 && j < CELLS_Y) { cellColor(i, j, want); want[3] = 255; ++covered; }
                        const uint8_t* q = pix + (size_t(py) * W + px) * 4;
                        int diff = 0;
                        for (int k = 0; k < 4; ++k) { diff = yr::max(diff, std::abs(int(q[k]) - int(want[k]))); }
                        ++checked;
                        if (diff > TOLERANCE) {
                            if (over < 8) { std::printf("[camera2d] f%u (%u,%u) got %u %u %u %u, want %u %u %u %u\n", frame, px, py, q[0], q[1], q[2], q[3], want[0], want[1], want[2], want[3]); }
                            ++over;
                        }
                        if (diff > maxDiff) { maxDiff = diff; wx = int(px); wy = int(py); }
                    }
                }
                std::printf("[camera2d] f%u %ux%u: checked %d (covered %d), skipped %d, over: %d, max %d at (%d,%d), component %d\n", frame, W, H, checked, covered,
                            skipped, over, maxDiff, wx, wy, int(compOk));
                return covered > 0 && over == 0 && compOk && !notClamped;
            }

            bool passed() const override { return !notClamped; }

        private:
            PassGraph* target = nullptr;
            SpritePipeline pipe;
            SpriteMaterial mat;
            SpriteBatch batch;
            RenderItem2D<> item;
            CameraRig2D rig;
            CameraRig2D* comp = nullptr;
            Entity entity;
            Scene2D<> scene;
            View2D view;
            uint32_t lastFrame = 0;
            bool notClamped = false;
            vec2 topLeft[MAX_FRAMES];
            float angle[MAX_FRAMES] = {};
            float zoom[MAX_FRAMES] = {};

            static vec2 targetAt(uint32_t f) { return vec2(780.0f + 60.0f * float(f), 520.0f + 40.0f * float(f)); }
        };
    }

    GpuTestBlock* createCamera2DBlock() { return new Camera2DBlock(); }
}
