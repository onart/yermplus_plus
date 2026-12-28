// gpucapturedraws 블록(spec-65 FC4c): 그리기 제한(GpuCaptureOptions::drawNode·drawCount·drawStep)이 정한 수까지만 그리는지 봅니다.
//   장면  그리기 다섯이 왼쪽부터 한 칸씩 밀리며 덮음(k 번째가 칸 k 부터 오른쪽 끝까지) — n 번까지 그린 그림의 답이 하나로 정해짐.
//         다섯 = draw · draw · drawIndirect · drawIndirectCount · draw(저장 버퍼가 없으면 모두 draw), 첫째 뒤에 검사에 걸리는 draw 하나(세지 않아야 함)
//         fs_draws(병렬) · 같은 이름 fs_draws(병렬, 앞의 둘만 그림) · fs_other(제한 밖) · fs_sub0 → fs_sub1(사슬) → 찍는 패스 fs_target(같은 다섯)
//   A     captureFrame 여섯 프레임, drawStep 1: 프레임 k 의 두 fs_draws 가 k 번까지. 내용은 그 노드만, fs_other 는 그대로
//   B     목록만, drawCount 2: 병렬로 기록해도 노드마다 따로 셈
//   C     없는 노드 이름: 아무것도 제한하지 않음
//   D     제한 없이 다시: 다 그림(앞 캡처의 제한이 남지 않음)
//   E·F   사슬: 뒤 서브패스를 0 번(LDR 이 지운 색) · 앞 서브패스를 0 번(뒤가 읽는 HDR 이 0)
// 찍는 그림은 제한 없는 다섯 띠입니다. 스위치를 끈 판은 그 그림만 봅니다.
#include "yr_gputest.h"
#include "../../src/core/yr_algorithm.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_gpu_capture.h"
#include "../../src/core/yr_json.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_string.h"
#include "../../src/core/yr_time.h"
#include "../../src/core/yr_unique_ptr.h"
#include "drawindirect_frag_yrsh.h"
#include "drawindirect_null_vert_yrsh.h"
#include "subpass_full_vert_yrsh.h"
#include "subpass_hdr_frag_yrsh.h"
#include "subpass_tone_frag_yrsh.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t SIDE = 16, DRAWS = 5;

        class GpuCaptureDrawsBlock final : public GpuTestBlock {
        public:
            bool setup(PassGraph& target) override {
                path = tempPath();
                (void)GpuCapture::prepare();
                ShaderModule vert = shader(drawindirect_null_vert_yrsh, drawindirect_null_vert_yrsh_size), frag = shader(drawindirect_frag_yrsh, drawindirect_frag_yrsh_size),
                             full = shader(subpass_full_vert_yrsh, subpass_full_vert_yrsh_size), hdr = shader(subpass_hdr_frag_yrsh, subpass_hdr_frag_yrsh_size),
                             tone = shader(subpass_tone_frag_yrsh, subpass_tone_frag_yrsh_size);
                RenderPassCreationOptions o;
                o.width = o.height = SIDE;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                std::memcpy(o.color[0].clear, CLEAR, sizeof(CLEAR));
                RenderPass passes[3];
                for (RenderPass& p : passes) { p = Graphics::createRenderPass(o); }
                RenderPassChainCreationOptions co;
                co.width = co.height = SIDE;
                co.color[0].format = TextureFormat::RGBA16_FLOAT;
                co.color[0].store = StoreOp::DISCARD;
                std::memset(co.color[0].clear, 0, sizeof(co.color[0].clear));
                co.color[1].format = TextureFormat::RGBA8_UNORM;
                co.color[1].sampledAfter = true;
                std::memcpy(co.color[1].clear, CLEAR, sizeof(CLEAR));
                co.subpassCount = 2;
                co.subpasses[0].colorMask = 0x1;
                co.subpasses[1].colorMask = 0x2;
                co.subpasses[1].inputMask = 0x1;
                RenderPassChain chain = Graphics::createRenderPassChain(co);
                if (!vert || !frag || !full || !hdr || !tone || !passes[0] || !passes[1] || !passes[2] || !chain) { return failed("objects"); }
                ShaderResourceSetCreationOptions inputs;
                inputs.shader = &tone;
                inputs.inputChain = &chain;
                inputs.inputSubpass = 1;
                toneDraw.set = Graphics::createShaderResourceSet(inputs);
                hdrDraw.pipeline = pipelineOf(full, hdr, chain.pass(0).targetLayout());
                toneDraw.pipeline = pipelineOf(full, tone, chain.pass(1).targetLayout());
                bands[0].pipeline = bands[1].pipeline = bands[2].pipeline = pipelineOf(vert, frag, passes[0].targetLayout());
                bands[3].pipeline = pipelineOf(vert, frag, target.getPass().targetLayout());
                bands[1].count = 2;
                if (!toneDraw.set || !hdrDraw.pipeline || !toneDraw.pipeline || !bands[0].pipeline || !bands[3].pipeline) { return failed("pipelines"); }
                if (Graphics::supports(GfxFeature::STORAGE_BUFFER)) {
                    const uint32_t words[5] = { 6, 1, 0, 0, 1 };   // DrawIndirectArgs 하나와 개수 1
                    StorageBufferCreationOptions bo;
                    bo.size = sizeof(words);
                    bo.indirect = true;
                    bo.initialData = words;
                    StorageBuffer args = Graphics::createStorageBuffer(bo);
                    if (!args) { return failed("args"); }
                    for (Bands& b : bands) { b.args = args; }
                }
                static const char* const NAMES[3] = { "fs_draws", "fs_draws", "fs_other" };
                for (uint32_t i = 0; i < 3; ++i) {
                    auto n = makeUnique<PassGraph>(passes[i], &bands[i]);
                    n->setDebugName(NAMES[i]);
                    n->setParallel(i < 2);
                    nodes.pushBack(UniquePtr<GfxGraph>(n.release()));
                }
                sub0 = makeUnique<SubpassGraph>(chain, 0, &hdrDraw);
                auto s1 = makeUnique<SubpassGraph>(chain, 1, &toneDraw);
                sub0->setDebugName("fs_sub0");
                s1->setDebugName("fs_sub1");
                s1->setPredecessor(0, sub0.get());
                nodes.pushBack(UniquePtr<GfxGraph>(s1.release()));
                target.setRecorder(&bands[3]);
                target.setDebugName("fs_target");
                for (uint32_t i = 0; i < nodes.size(); ++i) { target.setPredecessor(i, nodes[i].get()); }
                return true;
            }

            void update(uint32_t frame) override {
                if (finished) { return; }
#if !YR_GPU_CAPTURE
                (void)frame;
                finished = true;
#else
                if (frame < 2) { return; }
                GfxReason r = GfxReason::NONE;
                if (waiting) {
                    if (!GpuCapture::isDone(&r)) {
                        if (TimePoint::now() - openedAt > Duration::s(5)) { want(false, "never closed"); finished = true; }
                        return;
                    }
                    waiting = false;
                    want(r == GfxReason::NONE, "capture result");
                    checkStep();
                    ++step;
                }
                if (step == 6) { finished = true; return; }
                openedAt = TimePoint::now();
                waiting = true;
                GpuCaptureOptions o;
                static const char* const PICK[] = { "fs_draws" };
                static const char* const TONE[] = { "fs_sub1" };
                switch (step) {
                    case 0:
                        o.drawNode = "fs_draws";
                        o.drawStep = 1;
                        want(GpuCapture::captureFrame(path, DRAWS + 1, o) == GfxReason::NONE, "arm A");
                        return;
                    case 1:
                        o.drawNode = "fs_draws";
                        o.drawCount = 2;
                        o.drawStep = 7;   // 구간 캡처에는 듣지 않음
                        o.contents = false;
                        break;
                    case 2: o.drawNode = "fs_nowhere"; break;
                    case 3:
                        o.nodes = PICK;
                        o.nodeCount = 1;
                        break;
                    case 4: o.drawNode = "fs_sub1"; break;
                    default:
                        o.drawNode = "fs_sub0";
                        o.nodes = TONE;
                        o.nodeCount = 1;
                        break;
                }
                want(GpuCapture::begin(path, o) == GfxReason::NONE, "begin");   // 찍을 프레임이 지나면 틀이 그래프를 돌리지 않아 직접
                for (UniquePtr<GfxGraph>& n : nodes) { n->run(0); }
                want(GpuCapture::end() == GfxReason::NONE, "end");
#endif
            }

            bool busy() const override { return !finished; }

            bool check(uint32_t, const ReadbackResult& r) override {
                if (r.width % SIDE || r.format != TextureFormat::RGBA8_UNORM || r.size < size_t(r.width) * r.height * 4) { return false; }
                uint32_t bad = 0;
                for (uint32_t y = 0; y < r.height; ++y) {
                    const uint8_t* row = static_cast<const uint8_t*>(r.data) + size_t(y) * r.rowBytes;
                    for (uint32_t x = 0; x < r.width; ++x) { bad += std::memcmp(row + size_t(x) * 4, answer(x / (r.width / SIDE), DRAWS), 4) != 0; }
                }
                if (bad) { YR_LOG("[gpucapturedraws] the picture has %u wrong pixels\n", bad); }
                return bad == 0;
            }

            bool passed() const override {
                std::remove(path.cStr());
                std::remove(binPath().cStr());
                YR_LOG("[gpucapturedraws] %s: %u checks, %u failed\n", backendName(), checks, wrong);
                return finished && wrong == 0;
            }

        private:
            static constexpr float CLEAR[4] = { 0.2f, 0.4f, 0.6f, 1.0f };
            static constexpr uint8_t CLEARED[4] = { 51, 102, 153, 255 };
            static constexpr uint8_t COLORS[DRAWS][4] = { { 255, 0, 0, 255 }, { 0, 255, 0, 255 }, { 0, 0, 255, 255 }, { 255, 255, 0, 255 }, { 255, 0, 255, 255 } };

            /// 그리기 count 개까지 그린 그림에서 칸 x 의 색.
            static const uint8_t* answer(uint32_t x, uint32_t count) { return count ? COLORS[yr::min(x, count - 1)] : CLEARED; }

            struct Bands final : PassRecorder {
                Pipeline pipeline;
                StorageBuffer args;
                uint32_t count = DRAWS;
                void record(RenderPass& pass) override {
                    pass.bindPipeline(pipeline);
                    for (uint32_t k = 0; k < count; ++k) {
                        const float left = -1.0f + float(k) * 2.0f / float(SIDE);
                        const float push[8] = { COLORS[k][0] / 255.0f, COLORS[k][1] / 255.0f, COLORS[k][2] / 255.0f, 1, left, 1.0f - left, 0, 0 };
                        pass.push(push, sizeof(push));
                        if (k == 2 && args) { pass.drawIndirect(nullptr, args, 0); }
                        else if (k == 3 && args) { pass.drawIndirectCount(nullptr, args, 0, args, 16, 1); }
                        else { pass.draw(nullptr, 0, 6); }
                        if (k == 0) { pass.draw(nullptr, 0, 0); }   // 거절(널 메시 + 개수 0)
                    }
                }
            };

            struct Full final : PassRecorder {
                Pipeline pipeline;
                ShaderResourceSet set;
                void record(RenderPass& pass) override {
                    pass.bindPipeline(pipeline);
                    if (set) { pass.bindSet(0, set); }
                    pass.draw(nullptr, 0, 3);
                }
            };

            static ShaderModule shader(const void* data, size_t size) {
                ShaderModuleCreationOptions o{ data, size };
                return Graphics::createShaderModule(o);
            }

            static Pipeline pipelineOf(const ShaderModule& vs, const ShaderModule& fs, const TargetLayout& layout) {
                PipelineCreationOptions p;
                p.vertexShader = &vs;
                p.fragmentShader = &fs;
                p.cullMode = Culling::NONE;
                p.targets = layout;
                return Graphics::createPipeline(p);
            }

            void want(bool ok, const char* what, uint32_t at = 0) {
                ++checks;
                if (!ok) {
                    ++wrong;
                    YR_LOG("[gpucapturedraws] WRONG step %u: %s (%u)\n", step, what, at);
                }
            }

            static bool failed(const char* what) {
                YR_LOG("[gpucapturedraws] %s (result %u reason %u)\n", what, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                return false;
            }

            String tempPath() const {
                const char* base = std::getenv("TEMP");
                if (!base) { base = std::getenv("TMPDIR"); }   // android: 앱의 캐시 폴더
                return String(base ? base : "/tmp") + "/yr_gpucapturedraws_" + backendName() + "_" + String::number(uint32_t(uintptr_t(this) >> 4)) + ".json";
            }
            String binPath() const { return String(path.cStr(), path.size() - 5) + ".bin"; }

            template<class T>
            static Array<T> readFile(const String& from) {
                Array<T> out;
                if (std::FILE* f = std::fopen(from.cStr(), "rb")) {
                    T buffer[4096];
                    for (size_t n; (n = std::fread(buffer, 1, sizeof(buffer), f)) > 0;) { out.insert(out.end(), buffer, buffer + n); }
                    std::fclose(f);
                }
                return out;
            }

            static bool textIs(const Json* j, const char* expected) { return j && j->isString() && std::strcmp(j->asString(), expected) == 0; }

            /// 색 타깃의 바이트(없으면 nullptr).
            const uint8_t* colorOf(const Json& node, uint32_t slot) const {
                const Json* list = node.find("contents");
                for (size_t i = 0; list && i < list->size(); ++i) {
                    const Json& c = list->at(i);
                    if (!textIs(c.find("kind"), "color") || uint32_t(c.value("slot", 0)) != slot || !c.find("at")) { continue; }
                    const size_t at = size_t(c.value("at", 0));
                    if (c.value("size", 0) == int(SIDE * SIDE * 4) && at + SIDE * SIDE * 4 <= bin.size()) { return bin.data() + at; }
                }
                return nullptr;
            }

            void wantBands(const Json& node, uint32_t count, uint32_t at) {
                const uint8_t* p = colorOf(node, 0);
                want(p != nullptr, "color contents", at);
                uint32_t bad = 0;
                for (uint32_t i = 0; p && i < SIDE * SIDE; ++i) { bad += std::memcmp(p + size_t(i) * 4, answer(i % SIDE, count), 4) != 0; }
                want(bad == 0, "band pixels", at);
            }

            /// 명령의 표시: 거절된 것은 skipped, limit 번째부터는 limited, 나머지는 표시 없음.
            void wantFlags(const Json& node, uint32_t limit, uint32_t draws, uint32_t at) {
                const Json* list = node.find("commands");
                uint32_t seen = 0, refused = 0;
                bool ok = list != nullptr;
                for (size_t i = 0; list && i < list->size(); ++i) {
                    const Json& c = list->at(i);
                    if (std::strncmp(c.value("op", "?"), "draw", 4) != 0) { ok = ok && !c.contains("limited"); continue; }
                    if (c.value("skipped", false)) { ++refused; ok = ok && !c.contains("limited"); continue; }
                    ok = ok && c.value("limited", false) == (seen >= limit);
                    ++seen;
                }
                want(ok && seen == draws && refused == 1, "command flags", at);
            }

            void checkStep() {
                const Array<char> text = readFile<char>(path);
                const Json file = Json::parse(text.data(), text.size());
                bin = readFile<uint8_t>(binPath());
                const Json* list = file.isObject() ? file.find("nodes") : nullptr;
                want(list != nullptr, "file parses");
                uint32_t limited = 0, others = 0, tones = 0;
                for (size_t i = 0; list && i < list->size(); ++i) {
                    const Json& n = list->at(i);
                    const uint32_t frame = uint32_t(n.value("frame", 0));
                    if (textIs(n.find("name"), "fs_draws")) {
                        const uint32_t draws = limited++ % 2 ? 2 : DRAWS;   // 도는 차례: 다섯짜리, 둘짜리
                        const uint32_t limit = step == 0 ? frame : step == 1 ? 2 : DRAWS;
                        wantFlags(n, limit, draws, frame);
                        const bool marked = step < 2;
                        want(n.contains("drawLimit") == marked && (!marked || (uint32_t(n.value("drawLimit", 99)) == limit && uint32_t(n.value("draws", 0)) == draws)),
                             "drawLimit and draws", frame);
                        if (step == 0 || step == 3) { wantBands(n, yr::min(limit, draws), frame); }
                        if (step == 1) {
                            const Json* u = n.find("unstable");
                            want(u && u->value("parallel", false) == Graphics::supports(GfxFeature::PARALLEL_RECORDING), "recorded in parallel where supported");
                            want(!n.contains("contents"), "B lists only");
                        }
                        if (step > 3) { want(!n.contains("contents"), "contents of the chain only"); }
                    }
                    else if (textIs(n.find("name"), "fs_other")) {
                        ++others;
                        want(!n.contains("drawLimit") && (step == 2 || !n.contains("contents")), "the other node is untouched", frame);
                        wantFlags(n, DRAWS, DRAWS, frame);
                    }
                    else if (textIs(n.find("name"), "fs_sub1") && step >= 4) {
                        ++tones;
                        const uint8_t* p = colorOf(n, 1);
                        want(p != nullptr, "chain contents");
                        static constexpr uint8_t BLACK[3] = { 0, 0, 0 };
                        uint32_t bad = 0;
                        for (uint32_t k = 0; p && k < SIDE * SIDE; ++k) { bad += std::memcmp(p + size_t(k) * 4, step == 4 ? CLEARED : BLACK, 3) != 0; }
                        want(bad == 0, "chain pixels", bad);
                    }
                }
                const uint32_t frames = step == 0 ? DRAWS + 1 : 1;
                want(limited == frames * 2 && others == frames && tones == (step >= 4 ? 1u : 0u), "nodes found");
                if (step == 0) { want(file.isObject() && uint32_t(file.value("frames", 0)) == frames, "frames"); }
            }

            bool finished = false, waiting = false;
            uint32_t step = 0, checks = 0, wrong = 0;
            TimePoint openedAt{};
            String path;
            Array<uint8_t> bin;
            Bands bands[4];
            Full hdrDraw, toneDraw;
            UniquePtr<SubpassGraph> sub0;
            Array<UniquePtr<GfxGraph>> nodes;
        };
    }

    GpuTestBlock* createGpuCaptureDrawsBlock() { return new GpuCaptureDrawsBlock; }
}
