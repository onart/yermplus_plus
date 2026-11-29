// indirectperf 블록(spec-34 IBe): 간접 그리기·자원 표의 비용을 단계마다 잽니다. 통과 기준 없는 실측입니다(os2dperf 꼴 — 빌드 하나·실행 한 번에서
// 단계를 시간차로 바꿈). 물체는 화면 안 작은 사각형(LCG), 물체 하나 = vec4 둘(NDC 사각형, 색), 기록 번호 속성 메시(uint 0..N-1).
// 단계(프레임은 1 부터, 단계마다 PHASE 프레임, 앞 WARM 프레임은 빼고 셈):
//   direct_1k·10k·100k  물체마다 draw 하나(firstInstance = 물체, 기록 번호 속성) — 그리기 수만큼 CPU 기록
//   multi_1k·10k·100k   CPU 가 쓴 인자(DrawIndirectArgs{6, 1, 0, i}) 로 drawIndirect 하나(다중 — 없는 백엔드는 백엔드가 하나씩)
//   cull_1k·10k·100k    컴퓨트(indirectcull.comp — 지우기·memoryBarrier·컬링, 다섯에 넷이 보임)가 쓴 인자로 drawIndirectCount 하나
//                       (컴퓨트 GPU 시간은 단계 구간 밖 — 노드 줄, 실행 끝 [gpu] 줄)
//   attr_100k           인스턴스 그리기 하나(기록 번호 속성)  / noattr_100k  같은 그리기, 속성 없이 gl_InstanceIndex(속성 길 비용)
//   setswap_10k         텍스처 64 장 — 물체마다 bindSet(텍스처 i mod 64) + draw 하나(머티리얼 세트 길)
//   table_10k           같은 물체·텍스처를 자원 표 하나로 그리기 하나(TEXTURE_TABLE 이 없는 백엔드는 이 단계를 건너뜀 — 값 없음)
// GPU 는 단계 이름의 구간(GpuScope)으로 감싸 측정 창에서 단계마다 붙잡고, CPU 기록 시간(record 콜백)도 잽니다. 결과는 끝(passed)에 YR_LOG.
// 찍을 프레임은 마지막 단계 뒤 하나(--frames 521, 그림은 대조하지 않음 — noref).
#include "yr_gputest.h"
#include "../../src/core/yr_app.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_gpu_profile.h"
#include "../../src/core/yr_log.h"
#include "indirectcull_comp_yrsh.h"
#include "indirectcull_vert_yrsh.h"
#include "indirectperf_inst_vert_yrsh.h"
#include "indirectperf_tex_vert_yrsh.h"
#include "drawindirect_frag_yrsh.h"
#include "tableset_frag_yrsh.h"
#include "texturetable_frag_yrsh.h"

#include <cstring>
#include "../../src/core/yr_algorithm.h"
#include "../../src/core/yr_array.h"

namespace yr {
    namespace {
        constexpr uint32_t PHASE = 40;
        constexpr uint32_t WARM = 5;
        constexpr uint32_t PHASES = 13;
        const char* const NAMES[PHASES] = { "direct_1k", "direct_10k", "direct_100k", "multi_1k", "multi_10k", "multi_100k", "cull_1k", "cull_10k", "cull_100k",
                                            "attr_100k", "noattr_100k", "setswap_10k", "table_10k" };
        constexpr uint32_t COUNT[PHASES] = { 1000, 10000, 100000, 1000, 10000, 100000, 1000, 10000, 100000, 100000, 100000, 10000, 10000 };
        enum Kind : uint32_t { DIRECT, MULTI, CULL, ATTR, NOATTR, SETSWAP, TABLE };
        constexpr Kind KIND[PHASES] = { DIRECT, DIRECT, DIRECT, MULTI, MULTI, MULTI, CULL, CULL, CULL, ATTR, NOATTR, SETSWAP, TABLE };
        constexpr uint32_t MAX_OBJECTS = 100000, TEXTURES = 64;

        double median(Array<double> v) {
            if (v.empty()) { return 0; }
            yr::sort(v.begin(), v.end());
            return v[v.size() / 2];
        }
        double minimum(const Array<double>& v) {
            double m = v.empty() ? 0 : v[0];
            for (double x : v) { m = yr::min(m, x); }
            return m;
        }

        struct Lcg {
            uint32_t s;
            float next() { s = s * 1664525u + 1013904223u; return float(s >> 8) / 16777216.0f; }
            float range(float a, float b) { return a + (b - a) * next(); }
        };

        class IndirectPerfBlock final : public GpuTestBlock, public PassRecorder, public ComputeRecorder {
        public:
            ~IndirectPerfBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                YR_LOG("[indirectperf] MULTI_DRAW_INDIRECT %d DRAW_INDIRECT_COUNT %d TEXTURE_TABLE %d maxDrawIndirectCount %u\n",
                       int(Graphics::supports(GfxFeature::MULTI_DRAW_INDIRECT)), int(Graphics::supports(GfxFeature::DRAW_INDIRECT_COUNT)),
                       int(Graphics::supports(GfxFeature::TEXTURE_TABLE)), Graphics::limits().maxDrawIndirectCount);
                if (!Graphics::supports(GfxFeature::STORAGE_BUFFER) || !Graphics::supports(GfxFeature::INDIRECT_FIRST_INSTANCE)) {
                    YR_LOG("[indirectperf] needs STORAGE_BUFFER and INDIRECT_FIRST_INSTANCE\n");
                    return false;
                }
                // 물체: 화면 안 2~6 픽셀 사각형(NDC 는 y 위 — 그림은 대조하지 않으므로 클립 규약을 맞추지 않음), 색 LCG
                Array<float> obj(size_t(MAX_OBJECTS) * 8);
                Lcg r{ 4242u };
                const float w = float(target.getPass().width()), h = float(target.getPass().height());
                for (uint32_t i = 0; i < MAX_OBJECTS; ++i) {
                    const float x = r.range(0, w - 6), y = r.range(0, h - 6), s = r.range(2, 6);
                    float* o = obj.data() + size_t(i) * 8;
                    o[0] = x / w * 2.0f - 1.0f;
                    o[1] = y / h * 2.0f - 1.0f;
                    o[2] = (x + s) / w * 2.0f - 1.0f;
                    o[3] = (y + s) / h * 2.0f - 1.0f;
                    o[4] = r.next(); o[5] = r.next(); o[6] = r.next(); o[7] = 1.0f;
                }
                StorageBufferCreationOptions ob;
                ob.size = uint32_t(obj.size() * sizeof(float));
                ob.initialData = obj.data();
                objects = Graphics::createStorageBuffer(ob);
                Array<uint32_t> records(MAX_OBJECTS);
                Array<DrawIndirectArgs> args(MAX_OBJECTS);
                for (uint32_t i = 0; i < MAX_OBJECTS; ++i) {
                    records[i] = i;
                    args[i] = DrawIndirectArgs{ 6, 1, 0, i };
                }
                MeshCreationOptions mo;
                mo.vertices = records.data();
                mo.vertexCount = MAX_OBJECTS;
                mo.vertexStride = 4;
                recordMesh = Graphics::createMesh(mo);
                StorageBufferCreationOptions ao;
                ao.indirect = true;
                ao.size = MAX_OBJECTS * uint32_t(sizeof(DrawIndirectArgs));
                ao.initialData = args.data();
                cpuArgs = Graphics::createStorageBuffer(ao);
                StorageBufferCreationOptions co;
                co.writable = true;
                co.indirect = true;
                co.size = MAX_OBJECTS * 16;
                cullA = Graphics::createStorageBuffer(co);
                co.size = MAX_OBJECTS * 32;
                cullB = Graphics::createStorageBuffer(co);
                co.size = 16;
                cullCount = Graphics::createStorageBuffer(co);
                if (!objects || !recordMesh || !cpuArgs || !cullA || !cullB || !cullCount) {
                    YR_LOG("[indirectperf] buffers (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }

                // 컴퓨트 컬링(indirectcull.comp 그대로 — 세트 0 A, 1 B, 2 개수)
                ShaderModuleCreationOptions cc{ indirectcull_comp_yrsh, indirectcull_comp_yrsh_size };
                cullShader = Graphics::createShaderModule(cc);
                ComputePipelineCreationOptions cp;
                cp.computeShader = &cullShader;
                cullPipe = cullShader ? Graphics::createComputePipeline(cp) : ComputePipeline();
                const StorageBuffer* cb[3] = { &cullA, &cullB, &cullCount };
                for (uint32_t k = 0; k < 3; ++k) {
                    ShaderResourceSetCreationOptions cs;
                    cs.shader = &cullShader;
                    cs.set = k;
                    cs.storageBuffers = &cb[k];
                    cs.storageBufferCount = 1;
                    cullSets[k] = cullPipe ? Graphics::createShaderResourceSet(cs) : ShaderResourceSet();
                    if (!cullSets[k]) { YR_LOG("[indirectperf] cull set %u\n", k); return false; }
                }

                // 그리기 파이프라인 셋: 기록 번호 속성(indirectcull.vert), 속성 없음(indirectperf_inst.vert), 텍스처(indirectperf_tex.vert + 세트 판·표 판)
                ShaderModuleCreationOptions av{ indirectcull_vert_yrsh, indirectcull_vert_yrsh_size };
                attrVert = Graphics::createShaderModule(av);
                ShaderModuleCreationOptions nv{ indirectperf_inst_vert_yrsh, indirectperf_inst_vert_yrsh_size };
                instVert = Graphics::createShaderModule(nv);
                ShaderModuleCreationOptions fc{ drawindirect_frag_yrsh, drawindirect_frag_yrsh_size };
                colorFrag = Graphics::createShaderModule(fc);
                const VertexAttribute rec[1] = { { 0, 0, 1, VertexType::U32, false } };
                PipelineCreationOptions p;
                p.vertexShader = &attrVert;
                p.fragmentShader = &colorFrag;
                p.instanceAttributes = rec;
                p.instanceAttributeCount = 1;
                p.instanceStride = 4;
                p.cullMode = Culling::NONE;
                p.targets = target.getPass().targetLayout();
                attrPipe = attrVert && colorFrag ? Graphics::createPipeline(p) : Pipeline();
                PipelineCreationOptions q = p;
                q.vertexShader = &instVert;
                q.instanceAttributes = nullptr;
                q.instanceAttributeCount = 0;
                q.instanceStride = 0;
                instPipe = instVert ? Graphics::createPipeline(q) : Pipeline();
                const StorageBuffer* objs[1] = { &objects };
                ShaderResourceSetCreationOptions os;
                os.shader = &attrVert;
                os.set = 0;
                os.storageBuffers = objs;
                os.storageBufferCount = 1;
                objectSet = attrPipe ? Graphics::createShaderResourceSet(os) : ShaderResourceSet();
                if (!objectSet || !instPipe) { YR_LOG("[indirectperf] draw pipelines (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                // 텍스처 64 장(단색 2×2), 세트 판(칸마다 세트) + 표 판(표 하나)
                ShaderModuleCreationOptions tv{ indirectperf_tex_vert_yrsh, indirectperf_tex_vert_yrsh_size };
                texVert = Graphics::createShaderModule(tv);
                ShaderModuleCreationOptions sf{ tableset_frag_yrsh, tableset_frag_yrsh_size };
                setFrag = Graphics::createShaderModule(sf);
                PipelineCreationOptions t = p;
                t.vertexShader = &texVert;
                t.fragmentShader = &setFrag;
                setPipe = texVert && setFrag ? Graphics::createPipeline(t) : Pipeline();
                SamplerCreationOptions sa;
                sa.magFilter = Filter::NEAREST;
                sa.minFilter = Filter::NEAREST;
                sampler = Graphics::createSampler(sa);
                ShaderResourceSetCreationOptions ts;
                ts.shader = &texVert;
                ts.set = 2;
                ts.storageBuffers = objs;
                ts.storageBufferCount = 1;
                texObjectSet = setPipe ? Graphics::createShaderResourceSet(ts) : ShaderResourceSet();
                if (!texObjectSet || !sampler) { YR_LOG("[indirectperf] texture pipeline (result %u)\n", unsigned(Graphics::lastResult())); return false; }
                for (uint32_t c = 0; c < TEXTURES; ++c) {
                    uint8_t texels[16];
                    for (uint32_t k = 0; k < 4; ++k) {
                        texels[k * 4 + 0] = uint8_t(c * 4);
                        texels[k * 4 + 1] = uint8_t(255 - c * 4);
                        texels[k * 4 + 2] = uint8_t(c * 37);
                        texels[k * 4 + 3] = 255;
                    }
                    TextureCreationOptions to;
                    to.width = 2;
                    to.height = 2;
                    to.data = texels;
                    textures[c] = Graphics::createTexture(to);
                    const Texture* tx[1] = { &textures[c] };
                    const Sampler* sp[1] = { &sampler };
                    ShaderResourceSetCreationOptions so;
                    so.shader = &setFrag;
                    so.set = 0;
                    so.textures = tx;
                    so.textureCount = 1;
                    so.samplers = sp;
                    so.samplerCount = 1;
                    texSets[c] = textures[c] ? Graphics::createShaderResourceSet(so) : ShaderResourceSet();
                    if (!texSets[c]) { YR_LOG("[indirectperf] texture set %u\n", c); return false; }
                }
                if (Graphics::supports(GfxFeature::TEXTURE_TABLE)) {
                    ShaderModuleCreationOptions tf{ texturetable_frag_yrsh, texturetable_frag_yrsh_size };
                    tableFrag = Graphics::createShaderModule(tf);
                    PipelineCreationOptions u = t;
                    u.fragmentShader = &tableFrag;
                    tablePipe = tableFrag ? Graphics::createPipeline(u) : Pipeline();
                    const Sampler* sp[1] = { &sampler };
                    ShaderResourceSetCreationOptions ss;
                    ss.shader = &tableFrag;
                    ss.set = 0;
                    ss.samplers = sp;
                    ss.samplerCount = 1;
                    samplerSet = tablePipe ? Graphics::createShaderResourceSet(ss) : ShaderResourceSet();
                    TextureTableCreationOptions tt;
                    tt.slotCount = TEXTURES;
                    table = Graphics::createTextureTable(tt);
                    if (!samplerSet || !table) { YR_LOG("[indirectperf] table path (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                    for (uint32_t c = 0; c < TEXTURES; ++c) {
                        if (table.add(textures[c]) != c) { YR_LOG("[indirectperf] table add %u\n", c); return false; }
                    }
                }

                computeNode.setRecorder(this);
                target.setPredecessor(0, &computeNode);
                target.setRecorder(this);
                return true;
            }

            void update(uint32_t frame) override {
                readGpu();
                phase = (frame - 1) / PHASE;
                counted = phase < PHASES && (frame - 1) % PHASE >= WARM;
                if (phase >= PHASES) { phase = PHASES - 1; }   // 찍는 프레임: 마지막 단계 그대로
            }

            void record(ComputePass& pass) override {
                if (KIND[phase] != CULL) { return; }
                const uint32_t n = COUNT[phase];
                pass.bindPipeline(cullPipe);
                for (uint32_t k = 0; k < 3; ++k) { pass.bindSet(k, cullSets[k]); }
                const uint32_t clear[4] = { 0, n, 0, 0 };
                pass.push(clear, sizeof(clear));
                pass.dispatch((n + 63) / 64);
                pass.memoryBarrier();
                const uint32_t cull[4] = { 1, n, 0, 0 };
                pass.push(cull, sizeof(cull));
                pass.dispatch((n + 63) / 64);
            }

            void record(RenderPass& pass) override {
                const Kind kind = KIND[phase];
                if (kind == TABLE && !table) { return; }   // 표가 없는 백엔드: 값 없음
                const uint32_t n = COUNT[phase];
                const uint32_t limit = yr::max(1u, Graphics::limits().maxDrawIndirectCount);
                const float place[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                const auto t0 = TimePoint::now();
                {
                    GpuScope scope(pass, NAMES[phase]);
                    if (kind == DIRECT || kind == MULTI || kind == CULL || kind == ATTR) {
                        pass.bindPipeline(attrPipe);
                        pass.bindSet(0, objectSet);
                        pass.push(place, sizeof(place));
                    }
                    if (kind == DIRECT) {
                        for (uint32_t i = 0; i < n; ++i) { pass.draw(nullptr, 0, 6, &recordMesh, i, 1); }
                    }
                    else if (kind == MULTI) {
                        for (uint32_t first = 0; first < n; first += limit) {
                            pass.drawIndirect(nullptr, cpuArgs, first * uint32_t(sizeof(DrawIndirectArgs)), yr::min(limit, n - first), 0, &recordMesh);
                        }
                    }
                    else if (kind == CULL) {
                        pass.drawIndirectCount(nullptr, cullA, 0, cullCount, 0, yr::min(limit, n), 16, &recordMesh);
                    }
                    else if (kind == ATTR) {
                        pass.draw(nullptr, 0, 6, &recordMesh, 0, n);
                    }
                    else if (kind == NOATTR) {
                        pass.bindPipeline(instPipe);
                        pass.bindSet(0, objectSet);
                        pass.push(place, sizeof(place));
                        pass.draw(nullptr, 0, 6, nullptr, 0, n);
                    }
                    else if (kind == SETSWAP) {
                        pass.bindPipeline(setPipe);
                        pass.bindSet(2, texObjectSet);
                        pass.push(place, sizeof(place));
                        for (uint32_t i = 0; i < n; ++i) {
                            pass.bindSet(0, texSets[i % TEXTURES]);
                            pass.draw(nullptr, 0, 6, &recordMesh, i, 1);
                        }
                    }
                    else {   // TABLE
                        pass.bindPipeline(tablePipe);
                        pass.bindSet(0, samplerSet);
                        pass.bindTable(1, table);
                        pass.bindSet(2, texObjectSet);
                        pass.push(place, sizeof(place));
                        pass.draw(nullptr, 0, 6, &recordMesh, 0, n);
                    }
                }
                const auto t1 = TimePoint::now();
                if (counted) { recordMs[phase].pushBack((t1 - t0).seconds() * 1e3); }
            }

            bool passed() const override {
                for (uint32_t p = 0; p < PHASES; ++p) {
                    YR_LOG("[indirectperf] %-12s record %.3f/%.3f ms (median/min)  gpu %.4f ms (%u samples)  objects %u\n", NAMES[p], median(recordMs[p].clone()),
                           minimum(recordMs[p]), double(gpuMs[p]), gpuSamples[p], COUNT[p]);
                }
                return true;
            }

        private:
            /// GPU 측정(1 초 창 평균)에서 단계 구간 "<노드>/<단계>" 의 값을 붙잡아 둠 — 표본이 가장 많을 때의 값(os2dperf 와 같음).
            void readGpu() {
                const GpuProfile prof = Context::gpuProfile();
                for (const GpuProfileEntry& e : prof.entries) {
                    if (!e.scope) { continue; }
                    const char* slash = std::strrchr(e.name, '/');
                    const char* name = slash ? slash + 1 : e.name;
                    for (uint32_t p = 0; p < PHASES; ++p) {
                        if (std::strcmp(name, NAMES[p]) == 0 && e.samples >= gpuSamples[p]) { gpuMs[p] = e.averageMs; gpuSamples[p] = e.samples; }
                    }
                }
            }

            PassGraph* node = nullptr;
            uint32_t phase = 0;
            bool counted = false;
            StorageBuffer objects, cpuArgs, cullA, cullB, cullCount;
            Mesh recordMesh;
            ShaderModule cullShader, attrVert, instVert, colorFrag, texVert, setFrag, tableFrag;
            ComputePipeline cullPipe;
            Pipeline attrPipe, instPipe, setPipe, tablePipe;
            ShaderResourceSet cullSets[3], objectSet, texObjectSet, texSets[TEXTURES], samplerSet;
            Sampler sampler;
            Texture textures[TEXTURES];
            TextureTable table;
            ComputeGraph computeNode;
            Array<double> recordMs[PHASES];
            float gpuMs[PHASES] = {};
            uint32_t gpuSamples[PHASES] = {};
        };
    }

    GpuTestBlock* createIndirectPerfBlock() { return new IndirectPerfBlock; }
}
