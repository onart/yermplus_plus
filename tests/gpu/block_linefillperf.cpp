// linefillperf 블록(SI-H3): 선 입력 조화 채우기(LineFill) 측정 — 통과 기준 없는 실측입니다(seedfillperf 꼴). Release + YERM_GPU_PROFILE=ON 에서 돌립니다.
//   장면  1024² 셋, 선은 프레임마다 조금씩 움직임(애니메이션 꼴 — PREVIOUS 가 앞 해에서 이어감). 값은 네 채널 모두 씀.
//         circles  원 둘(닫힘)·획·꺾은선(열림) — gpu/linefill 장면의 8 배, 프레임마다 (8 sin, 5 cos) px 안에서 옮김.
//         face     얼굴 키프레임 A·B 사이(윤곽 닫힘, 눈 둘·입·배경 꺾은선 열림) — 선을 t = 0.5 + 0.5 sin 으로 보간(SI-H 보간 그림의 장면 ×16/3).
//         strip    선형 값 육각형 + 오른쪽 가장자리에서 6 px 안쪽의 긴 획(얇은 주머니 — 수렴이 느린 모드), 획이 ±0.5 px 흔들림.
//   설정  시작 COARSE × 사이클 0·1·2·4·8, PREVIOUS × 사이클 0(짜기·옮기기만)·1·2·4. smoothSteps 기본(1).
//   GPU   설정마다 노드 "linefill" 하나만 걸고 WARM 프레임 데움 뒤 MEAS 프레임 동안 Context::gpuProfile() 의 그 줄 마지막 값 → 중앙값·최소·최대.
//         그 뒤 노드를 떼고(더 돌지 않음) 결과를 읽음 → 같은 선을 COARSE 사이클 REF_CYCLES 로 푼 기준 노드를 걸어 SETTLE 프레임 뒤 읽음.
//         기준은 GPU 풀이(gpu/linefill 에서 CPU 정답과 2e-5 안 — 1024² 의 CPU 정답은 수십 초라 쓰지 않음, 사용자 2026-12-06).
//   지표  픽셀 오차 = 네 채널 최대 절댓값 차, 기준 대비 평균·99 %·최대. PREVIOUS 는 움직이는 선을 따라가는 오차(지연 포함).
//   줄    [linefillperf] M<TAB>… 설정마다(머리 줄 [linefillperf] H 가 칸 이름). 끝에 done·frame.
//   찍을 프레임 5000(끝나면 노드를 떼고 빈 프레임). 그 전에 끝나지 않으면 실패(passed).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_algorithm.h"
#include "../../src/core/yr_gpu_profile.h"
#include "../../src/scene/yr_line_fill_gpu.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include "../../src/core/yr_unique_ptr.h"

namespace yr {
    namespace {
        constexpr uint32_t SIDE = 1024, SCENES = 3, CONFIGS = 9, WARM = 8, MEAS = 15, SETTLE = 2, REF_CYCLES = 40;
        constexpr const char* SCENE_NAMES[SCENES] = { "circles", "face", "strip" };
        constexpr LineFillStart CONFIG_START[CONFIGS] = { LineFillStart::COARSE, LineFillStart::COARSE, LineFillStart::COARSE, LineFillStart::COARSE, LineFillStart::COARSE,
                                                          LineFillStart::PREVIOUS, LineFillStart::PREVIOUS, LineFillStart::PREVIOUS, LineFillStart::PREVIOUS };
        constexpr uint32_t CONFIG_CYCLES[CONFIGS] = { 0, 1, 2, 4, 8, 0, 1, 2, 4 };
        constexpr float PI2 = 6.2831853f;

        enum class Stage : uint8_t { CONFIG, WARMING, MEASURING, READ_RUN, SETTLING, READ_REF, DONE, FAILED };

        class LineFillPerfBlock final : public GpuTestBlock {
        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                return o;
            }

            ~LineFillPerfBlock() override {
                if (target) { target->setPredecessor(0, nullptr); }
            }

            bool setup(PassGraph& t) override {
                target = &t;
                if (!Graphics::supports(GfxFeature::COMPUTE) || !Graphics::supports(GfxFeature::STORAGE_BUFFER)) {
                    GpuTest::skipped("COMPUTE");
                    stage = Stage::DONE;
                    return true;
                }
                run.reset(new LineFill);
                reference.reset(new LineFill);
                if (!run->create() || !reference->create()) { YR_LOG("[linefillperf] create failed\n"); return false; }
                reference->setDebugName("linefill_ref");
                Context::setGpuProfile(true);
                YR_LOG("[linefillperf] H\tM\tscene\tside\tstart\tcycles\tlevels\tvertices\tgpu_ms_median\tgpu_ms_min\tgpu_ms_max\tgpu_n\tmemory_bytes\terr_mean\terr_p99\terr_max\tnonfinite_run\tnonfinite_ref\tsample_center\tsample_pocket\n");
                return true;
            }

            void update(uint32_t frame) override {
                if (stage == Stage::DONE || stage == Stage::FAILED) { return; }
                if (stage == Stage::CONFIG) {
                    if (config == CONFIGS) { config = 0; ++scene; }
                    // 진단: YR_LINEFILLPERF_SCENE=<번호> 면 그 장면만.
                    const char* only = std::getenv("YR_LINEFILLPERF_SCENE");
                    if (only && scene < SCENES && scene != uint32_t(std::atoi(only))) { ++scene; config = 0; stage = Stage::CONFIG; return; }
                    if (scene == SCENES) {
                        target->setPredecessor(0, nullptr);
                        stage = Stage::DONE;
                        YR_LOG("[linefillperf] done at frame %u\n", frame);
                        return;
                    }
                    params = LineFillParams();
                    params.start = CONFIG_START[config];
                    params.cycles = CONFIG_CYCLES[config];
                    // PREVIOUS 는 첫 프레임이 COARSE 로 풀림(앞 해 없음) — 데움 안에 듦.
                    if (!setLines(*run, params)) { stage = Stage::FAILED; return; }
                    target->setPredecessor(0, run.get());
                    counter = 0;
                    timeCount = 0;
                    profileReason = GfxReason::NONE;
                    stage = Stage::WARMING;
                    return;
                }
                if (stage == Stage::WARMING || stage == Stage::MEASURING) {
                    if (stage == Stage::MEASURING) {
                        GpuProfile p = Context::gpuProfile();
                        profileReason = p.reason;
                        for (const GpuProfileEntry& e : p.entries) {
                            if (e.scope == 0 && e.samples > 0 && std::strcmp(e.name, "linefill") == 0) { times[timeCount++] = e.lastMs; break; }
                        }
                        if (++counter >= MEAS) {
                            // 노드를 떼어 마지막으로 돈 결과(직전 프레임의 선)를 그대로 읽음.
                            target->setPredecessor(0, nullptr);
                            ++pending;
                            Graphics::readback(run->output(), 0, uint64_t(SIDE) * SIDE * 16, onRead, this);
                            stage = Stage::READ_RUN;
                            return;
                        }
                    }
                    else if (++counter >= WARM) { counter = 0; stage = Stage::MEASURING; }
                    ++phase;
                    if (!setLines(*run, params)) { stage = Stage::FAILED; }
                    return;
                }
                if (stage == Stage::READ_RUN) {
                    if (pending > 0) { return; }
                    // 기준: 방금 결과를 낸 선(phase − 1 이 아니라 run 에 마지막으로 준 선 = 지금 phase)으로 COARSE 사이클 REF_CYCLES.
                    LineFillParams rp;
                    rp.cycles = REF_CYCLES;
                    if (!setLines(*reference, rp)) { stage = Stage::FAILED; return; }
                    target->setPredecessor(0, reference.get());
                    counter = 0;
                    stage = Stage::SETTLING;
                    return;
                }
                if (stage == Stage::SETTLING) {
                    if (++counter < SETTLE) { return; }
                    target->setPredecessor(0, nullptr);
                    ++pending;
                    Graphics::readback(reference->output(), 0, uint64_t(SIDE) * SIDE * 16, onRead, this);
                    stage = Stage::READ_REF;
                    return;
                }
                if (stage == Stage::READ_REF) {
                    if (pending > 0) { return; }
                    report();
                    ++config;
                    stage = Stage::CONFIG;
                }
            }

            bool busy() const override { return pending > 0; }
            bool passed() const override { return stage == Stage::DONE && readFailures == 0; }

            bool check(uint32_t frame, const ReadbackResult&) override {
                if (stage != Stage::DONE) { YR_LOG("[linefillperf] not finished at frame %u (stage %u)\n", frame, unsigned(stage)); return false; }
                return readFailures == 0;
            }

        private:
            // 장면 scene 의 선을 지금 phase 로 지어 node 에 줌.
            bool setLines(LineFill& node, const LineFillParams& p) {
                vertices.clear();
                lines.clear();
                const float ph = float(phase);
                if (scene == 0) {
                    const float s = float(SIDE) / 128.0f;
                    const float dx = 8.0f * std::sin(ph * 0.03f), dy = 5.0f * std::cos(ph * 0.04f);
                    const float cx[2] = { 52.0f, 100.0f }, cy[2] = { 50.0f, 95.0f }, rr[2] = { 30.0f, 12.0f };
                    const uint32_t cn[2] = { 768, 384 };
                    for (int k = 0; k < 2; ++k) {
                        LineFillLine line;
                        line.first = uint32_t(vertices.size());
                        line.count = cn[k];
                        line.closed = true;
                        for (uint32_t j = 0; j < cn[k]; ++j) {
                            const float a = PI2 * float(j) / float(cn[k]);
                            LineFillVertex v;
                            v.x = (cx[k] + rr[k] * std::cos(a)) * s + dx;
                            v.y = (cy[k] + rr[k] * std::sin(a)) * s + dy;
                            v.value[0] = 0.5f + 0.3f * std::sin(2.0f * a) + 0.1f * std::cos(5.0f * a);
                            v.value[1] = 0.001f * v.x;
                            v.value[2] = k == 0 ? 0.9f : 0.2f;
                            v.value[3] = 0.5f + 0.5f * std::cos(a);
                            vertices.pushBack(v);
                        }
                        lines.pushBack(line);
                    }
                    const float open[5][3] = { { 85.0f, 20.0f, 1.0f }, { 84.0f, 80.0f, 0.9f }, { 10.0f, 110.0f, 0.1f }, { 60.0f, 100.0f, 0.7f }, { 120.0f, 118.0f, 0.3f } };
                    const uint32_t first[2] = { 0, 2 }, count[2] = { 2, 3 };
                    for (int k = 0; k < 2; ++k) {
                        LineFillLine line;
                        line.first = uint32_t(vertices.size());
                        line.count = count[k];
                        for (uint32_t j = 0; j < count[k]; ++j) {
                            LineFillVertex v;
                            v.x = open[first[k] + j][0] * s + dx;
                            v.y = open[first[k] + j][1] * s + dy;
                            v.value[0] = open[first[k] + j][2];
                            v.value[1] = 0.001f * v.x;
                            v.value[2] = 0.5f;
                            v.value[3] = 0.1f * float(j);
                            vertices.pushBack(v);
                        }
                        lines.pushBack(line);
                    }
                }
                else if (scene == 1) {
                    // 키프레임 A·B(192² 기준, ×SIDE/192) 사이를 t 로. 호는 모두 왼쪽 끝 → 오른쪽 끝(꼭짓점 대응).
                    const float k = float(SIDE) / 192.0f;
                    const float t = 0.5f + 0.5f * std::sin(ph * 0.05f);
                    // 선 다섯: 윤곽(타원, 128 점), 눈 둘(호 10 점), 입(호 12 점), 배경 꺾은선(4 점). 칸: cx, cy, rx, ry, 회전, a0, a1 (A·B).
                    const float shapes[4][2][7] = {
                        { { 86, 100, 55, 68, 0.0f, 0, 0 }, { 110, 96, 55, 68, 0.25f, 0, 0 } },
                        { { 66, 88, 13, 7, 0, 3.4416f, 5.9832f }, { 92, 90, 13, 5, 0, 2.8416f, 0.3f } },
                        { { 106, 88, 13, 7, 0, 3.4416f, 5.9832f }, { 128, 98, 13, 5, 0, 2.8416f, 0.3f } },
                        { { 86, 118, 24, 12, 0, 2.8416f, 0.3f }, { 104, 132, 14, 9, 0, 3.4416f, 5.9832f } } };
                    const uint32_t counts[4] = { 128, 10, 10, 12 };
                    const float colors[4][4] = { { 0.95f, 0.75f, 0.6f, 1.0f }, { 0.1f, 0.1f, 0.3f, 0.0f }, { 0.1f, 0.1f, 0.3f, 0.0f }, { 0.8f, 0.15f, 0.2f, 0.5f } };
                    for (int sh = 0; sh < 4; ++sh) {
                        LineFillLine line;
                        line.first = uint32_t(vertices.size());
                        line.count = counts[sh];
                        line.closed = sh == 0;
                        for (uint32_t j = 0; j < counts[sh]; ++j) {
                            float px[2], py[2];
                            for (int f = 0; f < 2; ++f) {
                                const float* q = shapes[sh][f];
                                const float a = sh == 0 ? PI2 * float(j) / float(counts[sh]) : q[5] + (q[6] - q[5]) * float(j) / float(counts[sh] - 1);
                                const float ex = q[2] * std::cos(a), ey = q[3] * std::sin(a);
                                px[f] = q[0] + std::cos(q[4]) * ex - std::sin(q[4]) * ey;
                                py[f] = q[1] + std::sin(q[4]) * ex + std::cos(q[4]) * ey;
                            }
                            LineFillVertex v;
                            v.x = (px[0] + t * (px[1] - px[0])) * k;
                            v.y = (py[0] + t * (py[1] - py[0])) * k;
                            const float shade = sh == 0 ? 0.75f + 0.25f * std::cos(PI2 * float(j) / float(counts[sh]) + 2.3f) : 1.0f;
                            for (int c = 0; c < 4; ++c) { v.value[c] = colors[sh][c] * (c < 3 ? shade : 1.0f); }
                            vertices.pushBack(v);
                        }
                        lines.pushBack(line);
                    }
                    const float bgA[4] = { 175, 182, 176, 184 }, bgB[4] = { 165, 188, 170, 180 }, bgX[4] = { 0, 60, 130, 191 };
                    LineFillLine bg;
                    bg.first = uint32_t(vertices.size());
                    bg.count = 4;
                    for (int j = 0; j < 4; ++j) {
                        LineFillVertex v;
                        v.x = bgX[j] * k;
                        v.y = (bgA[j] + t * (bgB[j] - bgA[j])) * k;
                        v.value[0] = 0.3f; v.value[1] = 0.5f; v.value[2] = 0.8f; v.value[3] = 0.25f;
                        vertices.pushBack(v);
                    }
                    lines.pushBack(bg);
                }
                else {
                    // 선형 값 육각형(가운데) + 오른쪽 가장자리 6 px 안쪽 긴 획(±0.5 px 흔들림).
                    LineFillLine hex;
                    hex.count = 6;
                    hex.closed = true;
                    for (uint32_t j = 0; j < 6; ++j) {
                        const float a = PI2 * float(j) / 6.0f + 0.2f;
                        LineFillVertex v;
                        v.x = 480.0f + 300.0f * std::cos(a);
                        v.y = 512.0f + 280.0f * std::sin(a);
                        v.value[0] = 0.001f * v.x + 0.002f * v.y + 0.3f;
                        v.value[1] = -0.0015f * v.x + 0.0005f * v.y;
                        v.value[2] = 2.0f - 0.001f * v.y;
                        v.value[3] = 0.5f;
                        vertices.pushBack(v);
                    }
                    lines.pushBack(hex);
                    const float sx = float(SIDE) - 6.0f + 0.5f * std::sin(ph * 0.1f);
                    LineFillLine stroke;
                    stroke.first = 6;
                    stroke.count = 2;
                    const float sy[2] = { 40.0f, 990.0f };
                    for (int j = 0; j < 2; ++j) {
                        LineFillVertex v;
                        v.x = sx;
                        v.y = sy[j];
                        v.value[0] = 0.001f * v.x + 0.002f * v.y + 0.3f;
                        v.value[1] = -0.0015f * v.x + 0.0005f * v.y;
                        v.value[2] = 2.0f - 0.001f * v.y;
                        v.value[3] = 0.0f;
                        vertices.pushBack(v);
                    }
                    lines.pushBack(stroke);
                }
                LineFillInput in;
                in.width = SIDE;
                in.height = SIDE;
                in.channels = 4;
                in.vertices = vertices.data();
                in.vertexCount = uint32_t(vertices.size());
                in.lines = lines.data();
                in.lineCount = uint32_t(lines.size());
                if (!node.setInput(in, p)) {
                    YR_LOG("[linefillperf] setInput failed (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }
                vertexCount = in.vertexCount;
                return true;
            }

            static void onRead(const ReadbackResult& rr, void* user) {
                LineFillPerfBlock* self = static_cast<LineFillPerfBlock*>(user);
                --self->pending;
                const size_t n = size_t(SIDE) * SIDE;
                Array<float>& dst = self->stage == Stage::READ_RUN ? self->runResult : self->refResult;
                if (rr.result != GfxResult::OK || rr.size < n * 16) {
                    YR_LOG("[linefillperf] readback failed (result %u size %zu)\n", unsigned(rr.result), rr.size);
                    ++self->readFailures;
                    dst.clear();
                    return;
                }
                dst.resize(n * 4);
                std::memcpy(dst.data(), rr.data, n * 16);
            }

            void report() {
                const size_t n = size_t(SIDE) * SIDE;
                double eSum = 0.0, eMax = 0.0, eP99 = 0.0;
                uint32_t badRun = 0, badRef = 0;
                float centerRun = 0.0f, centerRef = 0.0f, pocketRun = 0.0f, pocketRef = 0.0f;
                if (runResult.size() == n * 4 && refResult.size() == n * 4) {
                    // 유한하지 않은 값은 오차 비교(fabs > pe)를 빠져나가므로 따로 셈. 표본: 가운데·오른쪽 가장자리 주머니(1021, 500)의 채널 0.
                    for (size_t p = 0; p < n * 4; ++p) {
                        if (!std::isfinite(runResult[p])) { ++badRun; }
                        if (!std::isfinite(refResult[p])) { ++badRef; }
                    }
                    const size_t center = (size_t(SIDE) / 2 * SIDE + SIDE / 2) * 4, pocket = (size_t(500) * SIDE + 1021) * 4;
                    centerRun = runResult[center]; centerRef = refResult[center]; pocketRun = runResult[pocket]; pocketRef = refResult[pocket];
                    Array<float> errs;
                    errs.resize(n);
                    for (size_t p = 0; p < n; ++p) {
                        float pe = 0.0f;
                        for (int c = 0; c < 4; ++c) {
                            const float d = std::fabs(runResult[p * 4 + c] - refResult[p * 4 + c]);
                            pe = d > pe ? d : pe;
                        }
                        errs[p] = pe;
                        eSum += pe;
                        eMax = pe > eMax ? pe : eMax;
                    }
                    yr::sort(errs.data(), errs.data() + n);
                    eP99 = errs[size_t(double(n) * 0.99)];
                }
                float sorted[MEAS];
                for (uint32_t i = 0; i < timeCount; ++i) { sorted[i] = times[i]; }
                yr::sort(sorted, sorted + timeCount);
                const uint32_t tc = timeCount;
                if (tc == 0) { YR_LOG("[linefillperf] no GPU time (profile reason %u)\n", unsigned(profileReason)); }
                YR_LOG("[linefillperf] M\t%s\t%u\t%s\t%u\t%u\t%u\t%.4f\t%.4f\t%.4f\t%u\t%llu\t%.6g\t%.6g\t%.6g\t%u\t%u\t%g/%g\t%g/%g\n",
                       SCENE_NAMES[scene], SIDE, params.start == LineFillStart::COARSE ? "coarse" : "previous", params.cycles, run->levelCount(), vertexCount,
                       tc ? sorted[tc / 2] : 0.0f, tc ? sorted[0] : 0.0f, tc ? sorted[tc - 1] : 0.0f, tc, (unsigned long long)run->memorySize(),
                       eSum / double(n), eP99, eMax, badRun, badRef, centerRun, centerRef, pocketRun, pocketRef);
            }

            PassGraph* target = nullptr;
            UniquePtr<LineFill> run, reference;
            LineFillParams params;
            Array<LineFillVertex> vertices;
            Array<LineFillLine> lines;
            Array<float> runResult, refResult;
            Stage stage = Stage::CONFIG;
            uint32_t scene = 0, config = 0, counter = 0, phase = 0, vertexCount = 0;
            float times[MEAS] = {};
            uint32_t timeCount = 0, pending = 0, readFailures = 0;
            GfxReason profileReason = GfxReason::NONE;
        };
    }

    GpuTestBlock* createLineFillPerfBlock() { return new LineFillPerfBlock; }
}
