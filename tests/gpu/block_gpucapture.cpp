// gpucapture 블록(spec-65 FC1): 프레임 캡처를 엔진 API 로 열고 닫아, 나온 JSON 이 부른 그대로인지 봅니다(파일은 임시 폴더에 쓰고 지움).
//   장면  fc_side(64x64 패스, 화면에 걸린 선행 — 병렬로 바꿔 가며) → 찍는 패스 fc_target. update 가 프레임마다 유니폼 버퍼를 하나 갱신(노드 밖).
//         fc_compute(컴퓨트, 어느 트리에도 안 걸림 — 저장 버퍼가 없는 백엔드는 대신 fc_side 를 따로 돌림)
//   A     captureFrame, fc_side 직렬: 노드·명령·건너뜀·이름·자원이 부른 차례대로. 열린 동안 다시 열면 GPU_CAPTURE_BUSY
//   B·C   captureFrame, fc_side 병렬 두 번: "unstable" 을 빼면 A 와 같음(PARALLEL_RECORDING 이 있으면 병렬로 기록됐는지도 — YR_GFX_RECORD_THREADS=2)
//   D     begin/end 로 화면 밖 실행 하나와 업로드: inFrame 거짓·sink 참
//   E     captureGraph: 걸어 둔 그래프의 실행만(앞뒤의 갱신은 안 들어감)
//   거절  닫을 것 없는 end = NOT_OPEN, 걸기만 하고 end 로 거둠 = NOT_OPEN
//   최근  keepRecent(1) 을 처음부터 켜 둠: A~E 가 열린 동안 쉬고(병렬 기록 중인 것을 버리며 B 를 엶), 다시 모은 한 프레임을 saveRecent 로 — A 와 같음
//   F     (디버그 판의 흉내가 되는 백엔드만) 열어 둔 채 디바이스를 잃으면 GPU_CAPTURE_DEVICE_LOST 이고 파일이 없음.
//         YR_FC_LOSS=recent 면 대신 최근 목록만 켜 둔 채 잃고, 빈 프레임이 지난 뒤의 saveRecent 에 잃기 앞의 명령이 있는지 봄
// 스위치를 끈 판은 모두 GPU_CAPTURE_BUILD_OFF 인지 보고 끝냅니다. 답은 모든 백엔드에 하나입니다(목록의 꼴이 서로 같음).
#include "yr_gputest.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_gpu_capture.h"
#include "../../src/core/yr_json.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_string.h"
#include "../../src/core/yr_time.h"
#include "../../src/core/yr_unique_ptr.h"
#include "drawindirect_null_vert_yrsh.h"
#include "drawindirect_frag_yrsh.h"
#include "readbackorder_stamp_comp_yrsh.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace yr {
    namespace {
        /// 목록만(내용은 gpucapturedata 블록이 봄 — 내용을 담으면 병렬 표시가 직렬이 되어 B·C 를 볼 수 없음).
        const GpuCaptureOptions LIST{ false };

        class GpuCaptureBlock final : public GpuTestBlock {
        public:
            bool setup(PassGraph& target) override {
                for (const char* name : { "a", "b", "c", "d", "e", "f", "g" }) { paths.pushBack(tempPath(name)); }

                ShaderModuleCreationOptions vo{ drawindirect_null_vert_yrsh, drawindirect_null_vert_yrsh_size };
                vert = Graphics::createShaderModule(vo);
                ShaderModuleCreationOptions fo{ drawindirect_frag_yrsh, drawindirect_frag_yrsh_size };
                frag = Graphics::createShaderModule(fo);
                RenderPassCreationOptions so;
                so.width = 64;
                so.height = 64;
                so.color[0].format = TextureFormat::RGBA8_UNORM;
                RenderPass sidePass = Graphics::createRenderPass(so);
                if (!vert || !frag || !sidePass) { return failed("objects"); }
                sidePass.setDebugName("fc_side_pass");
                PipelineCreationOptions p;
                p.vertexShader = &vert;
                p.fragmentShader = &frag;
                p.cullMode = Culling::NONE;
                p.targets = sidePass.targetLayout();
                draws.sidePipe = Graphics::createPipeline(p);
                p.targets = target.getPass().targetLayout();
                draws.targetPipe = Graphics::createPipeline(p);
                UniformBufferCreationOptions uo;
                uo.size = 16;
                uniform = Graphics::createUniformBuffer(uo);
                if (!draws.sidePipe || !draws.targetPipe || !uniform) { return failed("pipelines"); }
                draws.sidePipe.setDebugName("fc_side_pipe");
                draws.targetPipe.setDebugName("fc_target_pipe");
                uniform.setDebugName("fc_uniform");
                side = makeUnique<PassGraph>(sidePass);
                side->setDebugName("fc_side");
                sideRecorder.draws = &draws;
                side->setRecorder(&sideRecorder);
                targetRecorder.draws = &draws;
                target.setRecorder(&targetRecorder);
                target.setDebugName("fc_target");
                target.setPredecessor(0, side.get());

                if (!Graphics::supports(GfxFeature::STORAGE_BUFFER)) {
                    GpuTest::skipped("STORAGE_BUFFER");
                    return true;
                }
                StorageBufferCreationOptions bo;
                bo.size = 16;
                bo.writable = true;
                stamp = Graphics::createStorageBuffer(bo);
                ShaderModuleCreationOptions co{ readbackorder_stamp_comp_yrsh, readbackorder_stamp_comp_yrsh_size };
                comp = Graphics::createShaderModule(co);
                ComputePipelineCreationOptions po;
                po.computeShader = &comp;
                computeRecorder.pipe = comp ? Graphics::createComputePipeline(po) : ComputePipeline();
                const StorageBuffer* buffers[1] = { &stamp };
                ShaderResourceSetCreationOptions sso;
                sso.shader = &comp;
                sso.storageBuffers = buffers;
                sso.storageBufferCount = 1;
                computeRecorder.set = computeRecorder.pipe ? Graphics::createShaderResourceSet(sso) : ShaderResourceSet();
                if (!stamp || !computeRecorder.set) { return failed("compute"); }
                compute = makeUnique<ComputeGraph>();
                compute->setRecorder(&computeRecorder);
                compute->setDebugName("fc_compute");
                return true;
            }

            void update(uint32_t frame) override {
                if (finished) { return; }
#if !YR_GPU_CAPTURE
                (void)frame;
                GfxReason done = GfxReason::NONE;
                want(GpuCapture::captureFrame(paths[0], 1, LIST) == GfxReason::GPU_CAPTURE_BUILD_OFF, "off: captureFrame");
                want(GpuCapture::begin(paths[0]) == GfxReason::GPU_CAPTURE_BUILD_OFF, "off: begin");
                want(GpuCapture::end() == GfxReason::GPU_CAPTURE_BUILD_OFF, "off: end");
                want(GpuCapture::captureGraph(*side, paths[0]) == GfxReason::GPU_CAPTURE_BUILD_OFF, "off: captureGraph");
                want(GpuCapture::isDone(&done) && done == GfxReason::GPU_CAPTURE_BUILD_OFF, "off: isDone");
                want(GpuCapture::keepRecent(1) == GfxReason::GPU_CAPTURE_BUILD_OFF, "off: keepRecent");
                want(GpuCapture::saveRecent(paths[0]) == GfxReason::GPU_CAPTURE_BUILD_OFF, "off: saveRecent");
                finished = true;
#else
                const float value[4] = { float(frame), 0, 0, 0 };
                if (frame < 10) { uniform.update(value); }
                GfxReason r = GfxReason::NONE;
                switch (frame) {
                    case 2:
                        want(GpuCapture::end() == GfxReason::GPU_CAPTURE_NOT_OPEN, "end without a capture");
                        want(GpuCapture::saveRecent(paths[6]) == GfxReason::GPU_CAPTURE_NOT_OPEN, "save without keepRecent");
                        want(GpuCapture::keepRecent(1) == GfxReason::NONE && GpuCapture::isDone(), "keepRecent");
                        want(GpuCapture::end() == GfxReason::GPU_CAPTURE_NOT_OPEN, "end does not close the recent list");
                        want(GpuCapture::captureFrame(paths[0], 1, LIST) == GfxReason::NONE, "arm A");   // 프레임 3
                        want(GpuCapture::captureFrame(paths[1], 1, LIST) == GfxReason::GPU_CAPTURE_BUSY, "arm twice");
                        want(!GpuCapture::isDone(), "armed is not done");
                        break;
                    case 3:
                        want(GpuCapture::begin(paths[1]) == GfxReason::GPU_CAPTURE_BUSY, "begin while open");
                        want(GpuCapture::captureGraph(*side, paths[1]) == GfxReason::GPU_CAPTURE_BUSY, "graph while open");
                        want(GpuCapture::saveRecent(paths[6]) == GfxReason::GPU_CAPTURE_BUSY, "save while open");
                        break;
                    case 4:
                        want(GpuCapture::isDone(&r) && r == GfxReason::NONE, "A done");
                        side->setParallel(true);
                        want(GpuCapture::captureFrame(paths[1], 1, LIST) == GfxReason::NONE, "arm B");   // 프레임 5
                        break;
                    case 6:
                        want(GpuCapture::isDone(&r) && r == GfxReason::NONE, "B done");
                        want(GpuCapture::captureFrame(paths[2], 1, LIST) == GfxReason::NONE, "arm C");   // 프레임 7
                        break;
                    case 8: {
                        want(GpuCapture::isDone(&r) && r == GfxReason::NONE, "C done");
                        side->setParallel(false);
                        GfxGraph& loose = compute ? static_cast<GfxGraph&>(*compute) : *side;
                        want(GpuCapture::begin(paths[3], LIST) == GfxReason::NONE, "begin D");
                        uniform.update(value);
                        loose.run(0);
                        want(GpuCapture::end() == GfxReason::NONE, "end D");
                        want(GpuCapture::isDone(&r) && r == GfxReason::NONE, "D done");
                        want(GpuCapture::captureGraph(loose, paths[4], LIST) == GfxReason::NONE, "arm E");
                        uniform.update(value);
                        loose.run(0);
                        uniform.update(value);
                        want(GpuCapture::isDone(&r) && r == GfxReason::NONE, "E done");
                        want(GpuCapture::captureFrame(paths[5]) == GfxReason::NONE, "arm to cancel");
                        GpuCapture::end();
                        want(GpuCapture::isDone(&r) && r == GfxReason::GPU_CAPTURE_NOT_OPEN, "canceled");
                        break;
                    }
                    case 9:
                        checkFiles();
                        break;
                    case 10:   // 프레임 8 끝에 다시 모으기 시작 → 프레임 9 하나
                        want(GpuCapture::saveRecent(paths[6]) == GfxReason::NONE, "save");
                        want(GpuCapture::isDone(&r) && r == GfxReason::NONE, "save done");
                        checkRecent();
                        want(GpuCapture::keepRecent(recentLoss ? 2 : 0) == GfxReason::NONE, "change keepRecent");
                        break;
                    default:
                        break;
                }
                if (!imageRead) { return; }   // 틀이 찍은 그림의 읽기까지 받은 뒤에 잃음(그 읽기가 DEVICE_LOST 로 끝나지 않게)
                if (!loseFrame) {
                    loseFrame = frame;
                    lostAt = TimePoint::now();
                    if (recentLoss) { side->run(0); }
                    else { want(GpuCapture::begin(paths[5]) == GfxReason::NONE, "begin F"); }
#ifndef NDEBUG
                    const bool lost = detail::simulateDeviceLost();   // 흉내는 디버그 판에만 있음
#else
                    const bool lost = false;
#endif
                    if (!lost) {
                        YR_LOG("[gpucapture] no device loss simulation here\n");
                        if (!recentLoss) { GpuCapture::end(); }
                        finished = true;
                    }
                    else {   // d3d12 는 낸 일의 펜스를 볼 때 잃음을 보고함(틀은 이제 그래프를 돌리지 않으므로 직접)
                        side->run(0);
                        Graphics::waitDeviceIdle();
                    }
                    return;
                }
                if (recentLoss) {
                    if (frame < loseFrame + 6) { return; }   // 돌려 두는 수(2)보다 많은 빈 프레임
                    want(!Graphics::isDeviceReady(), "the device is gone");
                    want(GpuCapture::saveRecent(paths[6]) == GfxReason::NONE && GpuCapture::isDone(&r) && r == GfxReason::NONE, "save after the loss");
                    Json j = read(paths[6]);
                    bool found = false;
                    for (size_t i = 0; j.isObject() && i < j["nodes"].size(); ++i) {
                        const Json& n = j["nodes"].at(i);
                        found = found || (textIs(n.find("name"), "fc_side") && !n.value("inFrame", true) && nodeIs(n, "pass", "fc_side", "targets bindPipeline push draw"));
                    }
                    want(found, "the commands before the loss are kept");
                    finished = true;
                    return;
                }
                if (!GpuCapture::isDone(&r)) {
                    if (TimePoint::now() - lostAt > Duration::s(5)) { want(false, "F never closed"); finished = true; }
                    return;
                }
                want(r == GfxReason::GPU_CAPTURE_DEVICE_LOST, "F reason");
                std::FILE* f = std::fopen(paths[5].cStr(), "rb");
                want(f == nullptr, "F wrote no file");
                if (f) { std::fclose(f); }
                finished = true;
#endif
            }

            bool check(uint32_t, const ReadbackResult&) override {
                imageRead = true;
                return true;
            }

            bool busy() const override { return !finished; }

            bool passed() const override {
                for (const String& p : paths) { std::remove(p.cStr()); }
                YR_LOG("[gpucapture] %s: %u checks, %u failed\n", backendName(), checks, wrong);
                return finished && wrong == 0;
            }

        private:
            struct Draws {
                Pipeline sidePipe, targetPipe;
            };

            struct SideRecorder final : PassRecorder {
                const Draws* draws = nullptr;
                void record(RenderPass& pass) override {
                    const float push[8] = { 0, 1, 0, 1, -1, 2, 0, 0 };
                    pass.bindPipeline(draws->sidePipe);
                    pass.push(push, sizeof(push));
                    pass.draw(nullptr, 0, 6);
                }
            };

            struct TargetRecorder final : PassRecorder {
                const Draws* draws = nullptr;
                void record(RenderPass& pass) override {
                    const float push[8] = { 1, 0, 0, 1, -1, 1, 0, 0 };
                    pass.setViewport(0, 0, float(pass.width()), float(pass.height()));
                    pass.setScissor(0, 0, pass.width(), pass.height());
                    pass.bindPipeline(draws->targetPipe);
                    pass.bindPipeline(draws->targetPipe);   // 엔진이 생략해도 목록에는 부른 대로
                    pass.push(push, sizeof(push));
                    pass.draw(nullptr, 0, 0);               // 거절(널 메시 + 개수 0) → "skipped"
                    pass.draw(nullptr, 0, 6);
                }
            };

            struct StampRecorder final : ComputeRecorder {
                ComputePipeline pipe;
                ShaderResourceSet set;
                void record(ComputePass& pass) override {
                    const uint32_t push[4] = { 1, 0, 0, 0 };
                    pass.bindPipeline(pipe);
                    pass.bindSet(0, set);
                    pass.push(push, sizeof(push));
                    pass.dispatch(1);
                }
            };

            void want(bool ok, const char* what) {
                ++checks;
                if (!ok) {
                    ++wrong;
                    YR_LOG("[gpucapture] WRONG: %s\n", what);
                }
            }

            static bool failed(const char* what) {
                YR_LOG("[gpucapture] %s (result %u reason %u)\n", what, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                return false;
            }

            String tempPath(const char* name) const {
                const char* base = std::getenv("TEMP");
                if (!base) { base = std::getenv("TMPDIR"); }   // android: 앱의 캐시 폴더
                return String(base ? base : "/tmp") + "/yr_gpucapture_" + backendName() + "_" + String::number(uint32_t(uintptr_t(this) >> 4)) + "_" + name + ".json";
            }

            static Json read(const String& path) {
                Array<char> text;
                if (std::FILE* f = std::fopen(path.cStr(), "rb")) {
                    char buffer[4096];
                    for (size_t n; (n = std::fread(buffer, 1, sizeof(buffer), f)) > 0;) { text.insert(text.end(), buffer, buffer + n); }
                    std::fclose(f);
                }
                return Json::parse(text.data(), text.size());
            }

            static bool textIs(const Json* j, const char* expected) { return j && j->isString() && std::strcmp(j->asString(), expected) == 0; }

            static void dropUnstable(Json* j) {
                j->erase("unstable");
                Json& nodes = (*j)["nodes"];
                for (size_t i = 0; i < nodes.size(); ++i) { nodes.at(i).erase("unstable"); }
            }

            /// 노드 하나의 종류·이름·명령 이름들(공백으로 가름, 앞의 '!' 는 건너뜀).
            bool nodeIs(const Json& n, const char* kind, const char* name, const char* ops) {
                String got;
                const Json* list = n.find("commands");
                for (size_t i = 0; list && i < list->size(); ++i) {
                    if (i) { got += " "; }
                    if (list->at(i).value("skipped", false)) { got += "!"; }
                    got += list->at(i).value("op", "?");
                }
                const bool ok = textIs(n.find("kind"), kind) && (!name || textIs(n.find("name"), name)) && got.view() == StringView(ops);
                if (!ok) { YR_LOG("[gpucapture] node %s \"%s\": %s\n", n.value("kind", "?"), n.value("name", ""), got.cStr()); }
                return ok;
            }

            /// 명령의 자원 칸이 이 이름의 자원을 가리키는가.
            static bool resourceIs(const Json& file, const Json& command, const char* key, const char* name) {
                const Json* id = command.find(key);
                const Json* list = file.find("resources");
                return id && id->isInteger() && list && size_t(id->asInt64()) < list->size() && textIs(list->at(size_t(id->asInt64())).find("name"), name);
            }

            void checkFiles() {
                Json a = read(paths[0]), b = read(paths[1]), c = read(paths[2]), d = read(paths[3]), e = read(paths[4]);
                const bool parsed = a.isObject() && b.isObject() && c.isObject() && d.isObject() && e.isObject();
                want(parsed, "files parse");
                if (!parsed) { return; }
                want(textIs(a.find("capture"), "frame") && textIs(d.find("capture"), "range") && textIs(e.find("capture"), "graph"), "capture names");
                want(textIs(a.find("backend"), backendName()), "backend name");

                Json& nodes = a["nodes"];
                want(nodes.size() == 3, "A has three nodes");
                if (nodes.size() == 3) {
                    want(nodeIs(nodes.at(0), "outside", nullptr, "update"), "A update");
                    want(nodeIs(nodes.at(1), "pass", "fc_side", "targets bindPipeline push draw"), "A side");
                    want(nodeIs(nodes.at(2), "pass", "fc_target", "targets setViewport setScissor bindPipeline bindPipeline push !draw draw"), "A target");
                    want(nodes.at(1).value("inFrame", false) && !nodes.at(1).contains("sink"), "A side in frame, not the sink");
                    want(nodes.at(2).value("inFrame", false) && nodes.at(2).value("sink", false), "A target in frame, the sink");
                    const Json& update = nodes.at(0)["commands"].at(0);
                    const Json& sideList = nodes.at(1)["commands"];
                    want(resourceIs(a, update, "resource", "fc_uniform") && update.value("size", 0) == 16, "A update names the buffer");
                    want(resourceIs(a, sideList.at(0), "pass", "fc_side_pass") && resourceIs(a, sideList.at(1), "pipeline", "fc_side_pipe"), "A side resources");
                    want(textIs(sideList.at(2).find("data"), "000000000000803f000000000000803f000080bf000000400000000000000000"), "A push bytes");
                    want(sideList.at(3).value("count", 0) == 6 && sideList.at(3).value("instanceCount", 0) == 1, "A draw counts");
                }
                const bool parallel = b["nodes"].size() == 3 && b["nodes"].at(1)["unstable"].value("parallel", false);
                want(parallel == Graphics::supports(GfxFeature::PARALLEL_RECORDING), "B recorded in parallel where supported");
                YR_LOG("[gpucapture] B parallel %d\n", int(parallel));
                dropUnstable(&a);
                dropUnstable(&b);
                dropUnstable(&c);
                want(a == b, "serial and parallel lists are the same");
                want(b == c, "two captures of the same scene are the same");

                const char* const kind = compute ? "compute" : "pass";
                const char* const name = compute ? "fc_compute" : "fc_side";
                const char* const ops = compute ? "bindPipeline bindSet push dispatch" : "targets bindPipeline push draw";
                want(d["nodes"].size() == 2, "D has two nodes");
                if (d["nodes"].size() == 2) {
                    want(nodeIs(d["nodes"].at(0), "outside", nullptr, "update"), "D update");
                    const Json& n = d["nodes"].at(1);
                    want(nodeIs(n, kind, name, ops), "D node");
                    want(!n.value("inFrame", true) && n.value("sink", false), "D node is outside the frame");
                }
                want(e["nodes"].size() == 1 && nodeIs(e["nodes"].at(0), kind, name, ops), "E has the graph only");
            }

            void checkRecent() {
                Json a = read(paths[0]), g = read(paths[6]);
                want(a.isObject() && g.isObject(), "recent parses");
                if (!a.isObject() || !g.isObject()) { return; }
                want(textIs(g.find("capture"), "recent") && g.value("frames", 0) == 1, "recent holds one frame");
                g.erase("frames");
                for (size_t i = 0; i < g["nodes"].size(); ++i) { g["nodes"].at(i).erase("frame"); }
                a.erase("capture");
                g.erase("capture");
                dropUnstable(&a);
                dropUnstable(&g);
                want(a == g, "the recent frame is the same as a captured one");
            }

            const bool recentLoss = std::getenv("YR_FC_LOSS") && std::strcmp(std::getenv("YR_FC_LOSS"), "recent") == 0;
            bool finished = false, imageRead = false;
            TimePoint lostAt{};
            uint32_t loseFrame = 0;
            uint32_t checks = 0, wrong = 0;
            Array<String> paths;
            ShaderModule vert, frag, comp;
            Draws draws;
            UniformBuffer uniform;
            StorageBuffer stamp;
            SideRecorder sideRecorder;
            TargetRecorder targetRecorder;
            StampRecorder computeRecorder;
            UniquePtr<PassGraph> side;
            UniquePtr<ComputeGraph> compute;
        };
    }

    GpuTestBlock* createGpuCaptureBlock() { return new GpuCaptureBlock; }
}
