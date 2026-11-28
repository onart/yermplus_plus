// drawindirect 블록(spec-34 IBa): CPU 가 쓴 간접 인자로 그린 것(RenderPass::drawIndirect)이 같은 범위의 직접 그리기(draw)와 픽셀까지 같은지 봅니다.
// 화면 왼쪽 절반은 직접, 오른쪽 절반은 간접(push 의 띠 위치만 NDC 1.0 = 320 픽셀 밀림). 띠 다섯(64 픽셀 간격, 너비 48 픽셀, 높이는 화면 전체라
// 클립 규약의 y 뒤집기와 무관). 크기 640x360 고정(띠 배치가 너비 640 에 맞춤).
//   띠 0  널 메시 정점 6: draw(nullptr, 0, 6) / DrawIndirectArgs{6, 1, 0, 0}(고정 인자 버퍼, offset 0)
//   띠 1  인덱스 메시(u16, 정점 8 = 사각형 A·B, 인덱스 18): draw(mesh, 12, 6)(인덱스 12~17 이 B 를 바로 가리킴) /
//         DrawIndexedIndirectArgs{6, 1, 6, 4, 0}(인덱스 6~11 은 A 꼴이고 vertexOffset 4 로 B) — firstIndex·vertexOffset 이 0 이 아님(GL 배치 확인)
//   띠 2  메시 + 인스턴스 메시(인스턴스 4 중 앞 3): draw(mesh, 0, 0, inst, 0, 3) / DrawIndirectArgs{6, 3, 0, 0}(고정 인자 버퍼, offset 16)
//   띠 3  동적·갱신 가능 인자 버퍼(칸 3, 매 프레임 칸 2 만 {6, 1, 0, 0} 으로 update): 직접은 draw(nullptr, 0, 6) / 간접은 offset = 칸 간격 × 2
//   띠 4  거절: 간접 용도가 아닌 저장 버퍼로 drawIndirect, 간격이 구조체보다 작음(drawCount 2·stride 8) — 둘 다 알리고 건너뛰어야 하므로
//         띠 전체가 검정(직접 쪽도 그리지 않음). IBa 에서는 drawCount 2 자체가 거절이었으나 IBb 가 다중을 열어 간격 거절로 바꿈
//   검사: 왼쪽 픽셀 (x, y)와 오른쪽 (x + 320, y)가 바이트로 같음, 띠 0~3 은 왼쪽에 그린 픽셀이 있음, 띠 4 는 양쪽 모두 검정.
// 저장 버퍼가 없는 백엔드(GLES 3.0·WebGL2)는 간접 용도 저장 버퍼 만들기가 UNSUPPORTED 인지 적고 그리지 않은 채 통과합니다(축 4).
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"
#include "drawindirect_null_vert_yrsh.h"
#include "drawindirect_mesh_vert_yrsh.h"
#include "drawindirect_inst_vert_yrsh.h"
#include "drawindirect_frag_yrsh.h"

#include <cstring>

namespace yr {
    namespace {
        constexpr uint32_t W = 640, H = 360, HALF = 320, BANDS = 5, BAND_PITCH = 64, BAND_WIDTH = 48;

        struct Push {
            float color[4];
            float place[4];   // x 띠 왼쪽(NDC), y 띠 너비(NDC)
        };

        class DrawIndirectBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~DrawIndirectBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            bool setup(PassGraph& target) override {
                node = &target;
                if (target.getPass().width() != W || target.getPass().height() != H) { YR_LOG("[drawindirect] size must be 640x360\n"); return false; }
                StorageBufferCreationOptions ao;
                ao.size = 32;
                ao.indirect = true;
                const DrawIndirectArgs fixedArgs[2] = { { 6, 1, 0, 0 }, { 6, 3, 0, 0 } };
                ao.initialData = fixedArgs;
                if (!Graphics::supports(GfxFeature::STORAGE_BUFFER)) {
                    const StorageBuffer b = Graphics::createStorageBuffer(ao);
                    YR_LOG("[drawindirect] no STORAGE_BUFFER: indirect storage buffer %s (result %u reason %u)\n", b ? "made" : "refused",
                           unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    skipped = true;
                    GpuTest::skipped("STORAGE_BUFFER");
                    target.setRecorder(this);
                    return !b && Graphics::lastResult() == GfxResult::UNSUPPORTED;
                }
                args = Graphics::createStorageBuffer(ao);
                StorageBufferCreationOptions io;
                io.size = 20;
                io.indirect = true;
                const DrawIndexedIndirectArgs indexedArgs{ 6, 1, 6, 4, 0 };
                io.initialData = &indexedArgs;
                indexedArgsBuffer = Graphics::createStorageBuffer(io);
                StorageBufferCreationOptions dy;
                dy.size = 16;
                dy.count = 3;
                dy.dynamic = true;
                dy.fixed = false;
                dy.indirect = true;
                dynamicArgs = Graphics::createStorageBuffer(dy);
                const uint32_t align = Graphics::limits().minStorageBufferOffsetAlignment;
                dynamicStride = align ? (16 + align - 1) / align * align : 16;
                StorageBufferCreationOptions po;   // 간접 용도가 아닌 버퍼(거절)
                po.size = 16;
                po.initialData = fixedArgs;
                plain = Graphics::createStorageBuffer(po);
                if (!args || !indexedArgsBuffer || !dynamicArgs || !plain) {
                    YR_LOG("[drawindirect] storage buffers (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                    return false;
                }

                // 메시: 사각형 A(띠 전체 폭·높이)·B(가운데 반 폭·반 높이), 인덱스 6~11 은 A 꼴(vertexOffset 로 B), 12~17 은 B 를 바로
                const float quads[16] = { 0.0f, -1.0f, 1.0f, -1.0f, 1.0f, 1.0f, 0.0f, 1.0f,
                                          0.25f, -0.5f, 0.75f, -0.5f, 0.75f, 0.5f, 0.25f, 0.5f };
                const uint16_t indices[18] = { 0, 1, 2, 0, 2, 3, 0, 1, 2, 0, 2, 3, 4, 5, 6, 4, 6, 7 };
                MeshCreationOptions mo;
                mo.vertices = quads;
                mo.vertexCount = 8;
                mo.vertexStride = 8;
                mo.indices = indices;
                mo.indexCount = 18;
                mo.indexSize = 2;
                indexedMesh = Graphics::createMesh(mo);
                // 좁은 사각형(띠 안 x 0~0.25, 인덱스 없음)과 인스턴스 넷(밀기, 밝기 — 바이트로 정확한 k/255)
                const float narrow[12] = { 0.0f, -1.0f, 0.25f, -1.0f, 0.25f, 1.0f, 0.0f, -1.0f, 0.25f, 1.0f, 0.0f, 1.0f };
                MeshCreationOptions no;
                no.vertices = narrow;
                no.vertexCount = 6;
                no.vertexStride = 8;
                narrowMesh = Graphics::createMesh(no);
                const float inst[8] = { 0.0f, 1.0f, 0.375f, 128.0f / 255.0f, 0.75f, 64.0f / 255.0f, 0.5f, 1.0f };
                MeshCreationOptions ino;
                ino.vertices = inst;
                ino.vertexCount = 4;
                ino.vertexStride = 8;
                instances = Graphics::createMesh(ino);
                if (!indexedMesh || !narrowMesh || !instances) { YR_LOG("[drawindirect] meshes (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }

                ShaderModuleCreationOptions nv{ drawindirect_null_vert_yrsh, drawindirect_null_vert_yrsh_size };
                nullVert = Graphics::createShaderModule(nv);
                ShaderModuleCreationOptions mv{ drawindirect_mesh_vert_yrsh, drawindirect_mesh_vert_yrsh_size };
                meshVert = Graphics::createShaderModule(mv);
                ShaderModuleCreationOptions iv{ drawindirect_inst_vert_yrsh, drawindirect_inst_vert_yrsh_size };
                instVert = Graphics::createShaderModule(iv);
                ShaderModuleCreationOptions fv{ drawindirect_frag_yrsh, drawindirect_frag_yrsh_size };
                frag = Graphics::createShaderModule(fv);
                if (!nullVert || !meshVert || !instVert || !frag) { YR_LOG("[drawindirect] shaders (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                PipelineCreationOptions p;
                p.vertexShader = &nullVert;
                p.fragmentShader = &frag;
                p.cullMode = Culling::NONE;
                p.targets = target.getPass().targetLayout();
                nullPipe = Graphics::createPipeline(p);
                const VertexAttribute pos[1] = { { 0, 0, 2, VertexType::F32, false } };
                p.vertexShader = &meshVert;
                p.vertexAttributes = pos;
                p.vertexAttributeCount = 1;
                p.vertexStride = 8;
                meshPipe = Graphics::createPipeline(p);
                const VertexAttribute ia[1] = { { 1, 0, 2, VertexType::F32, false } };
                p.vertexShader = &instVert;
                p.instanceAttributes = ia;
                p.instanceAttributeCount = 1;
                p.instanceStride = 8;
                instPipe = Graphics::createPipeline(p);
                if (!nullPipe || !meshPipe || !instPipe) { YR_LOG("[drawindirect] pipelines (result %u reason %u)\n", unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason())); return false; }
                target.setRecorder(this);
                return true;
            }

            void update(uint32_t frame) override {
                if (skipped) { return; }
                // 갱신 가능 인자: 칸 2 만 그리는 인자, 칸 0·1 은 0(잘못된 칸을 읽으면 그리지 않음). 매 프레임 새로 써서 링 사본을 넘김
                const DrawIndirectArgs zero{ 0, 0, 0, 0 };
                const DrawIndirectArgs draw{ 6, 1, 0, 0 };
                const bool ok = dynamicArgs.update(&zero, 0) && dynamicArgs.update(&zero, 1) && dynamicArgs.update(&draw, 2);
                if (!ok) {
                    YR_LOG("[drawindirect] frame %u: dynamic args update failed\n", frame);
                    updateFailed = true;
                }
            }

            void record(RenderPass& pass) override {
                if (skipped) { return; }
                const float red[4] = { 1.0f, 0.0f, 0.0f, 1.0f }, green[4] = { 0.0f, 1.0f, 0.0f, 1.0f }, blue[4] = { 0.0f, 0.0f, 1.0f, 1.0f },
                            yellow[4] = { 1.0f, 1.0f, 0.0f, 1.0f }, white[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
                for (uint32_t side = 0; side < 2; ++side) {
                    const bool indirect = side == 1;
                    // 띠 0: 널 메시
                    pass.bindPipeline(nullPipe);
                    pushBand(pass, red, 0, side);
                    if (indirect) { pass.drawIndirect(nullptr, args, 0); }
                    else { pass.draw(nullptr, 0, 6); }
                    // 띠 3: 갱신 가능 동적 인자 버퍼의 칸 2
                    pushBand(pass, yellow, 3, side);
                    if (indirect) { pass.drawIndirect(nullptr, dynamicArgs, dynamicStride * 2); }
                    else { pass.draw(nullptr, 0, 6); }
                    // 띠 4: 거절(간접 쪽만 부르고, 둘 다 건너뛰어야 함)
                    if (indirect) {
                        pushBand(pass, white, 4, side);
                        pass.drawIndirect(nullptr, plain, 0);
                        pass.drawIndirect(nullptr, args, 0, 2, 8);
                    }
                    // 띠 1: 인덱스 메시
                    pass.bindPipeline(meshPipe);
                    pushBand(pass, green, 1, side);
                    if (indirect) { pass.drawIndirect(&indexedMesh, indexedArgsBuffer, 0); }
                    else { pass.draw(&indexedMesh, 12, 6); }
                    // 띠 2: 인스턴스 메시 앞 3
                    pass.bindPipeline(instPipe);
                    pushBand(pass, blue, 2, side);
                    if (indirect) { pass.drawIndirect(&narrowMesh, args, sizeof(DrawIndirectArgs), 1, 0, &instances); }
                    else { pass.draw(&narrowMesh, 0, 0, &instances, 0, 3); }
                }
            }

            bool check(uint32_t frame, const ReadbackResult& r) override {
                if (skipped) { return true; }
                if (r.width != W || r.height != H || r.format != TextureFormat::RGBA8_UNORM) {
                    YR_LOG("[drawindirect] frame %u: %ux%u format %u\n", frame, r.width, r.height, unsigned(r.format));
                    return false;
                }
                const uint8_t* px = static_cast<const uint8_t*>(r.data);
                uint32_t differ = 0, drawn[BANDS] = {}, rightDrawn[BANDS] = {};
                for (uint32_t y = 0; y < H; ++y) {
                    for (uint32_t x = 0; x < HALF; ++x) {
                        const uint8_t* a = px + (size_t(y) * W + x) * 4;
                        const uint8_t* b = px + (size_t(y) * W + x + HALF) * 4;
                        if (std::memcmp(a, b, 4) != 0 && differ++ < 4) {
                            YR_LOG("[drawindirect] (%u, %u) direct (%u %u %u %u) indirect (%u %u %u %u)\n", x, y, a[0], a[1], a[2], a[3], b[0], b[1], b[2], b[3]);
                        }
                        const uint32_t band = x / BAND_PITCH;
                        if (band < BANDS) {
                            if (a[0] | a[1] | a[2]) { ++drawn[band]; }
                            if (b[0] | b[1] | b[2]) { ++rightDrawn[band]; }
                        }
                    }
                }
                bool ok = differ == 0 && !updateFailed;
                for (uint32_t k = 0; k < 4; ++k) { ok = ok && drawn[k] > 0; }
                ok = ok && drawn[4] == 0 && rightDrawn[4] == 0;
                YR_LOG("[drawindirect] frame %u: differing pixels %u, drawn per band %u %u %u %u %u (indirect %u %u %u %u %u)\n", frame, differ, drawn[0], drawn[1],
                       drawn[2], drawn[3], drawn[4], rightDrawn[0], rightDrawn[1], rightDrawn[2], rightDrawn[3], rightDrawn[4]);
                return ok;
            }

        private:
            void pushBand(RenderPass& pass, const float* color, uint32_t band, uint32_t side) {
                Push p;
                std::memcpy(p.color, color, sizeof(p.color));
                p.place[0] = -1.0f + float(band * BAND_PITCH + side * HALF) / float(HALF);
                p.place[1] = float(BAND_WIDTH) / float(HALF);
                p.place[2] = 0.0f;
                p.place[3] = 0.0f;
                pass.push(&p, sizeof(p));
            }

            PassGraph* node = nullptr;
            bool skipped = false, updateFailed = false;
            uint32_t dynamicStride = 16;
            StorageBuffer args, indexedArgsBuffer, dynamicArgs, plain;
            Mesh indexedMesh, narrowMesh, instances;
            ShaderModule nullVert, meshVert, instVert, frag;
            Pipeline nullPipe, meshPipe, instPipe;
        };
    }

    GpuTestBlock* createDrawIndirectBlock() { return new DrawIndirectBlock; }
}
