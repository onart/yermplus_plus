// limits 블록(spec-19): Graphics::limits(GfxLimits)의 값을 모두 찍고, 사양 최소 이상인지와 질의한 한도가 생성 거절과 같은 경계인지 봅니다.
//   찍기   칸 전부를 YR_LOG 로(android 몰아 확인 기록용).
//   최소   텍스처 2D·큐브 2048, 3D·층 256, 유니폼 16 KiB, 타깃 2048, 정점 속성 16·간격 255, 표본 1, 비등방 1 이상, 정렬은 0 아닌 2 의 거듭제곱.
//          컴퓨트가 있으면 저장 바인딩 2^27, 디스패치 축 65535, 작업 묶음 (128, 128, 64)·호출 128·공유 16 KiB 이상, 없으면 그 칸 0.
//          RAY_QUERY 가 있으면 가속 구조 칸이 0 아님, 없으면 0.
//   경계   한도 그 값은 만들어지고(큰 값은 상한까지 줄여 만들어 봄) 하나 넘으면 UNSUPPORTED + 그 칸의 이유:
//          유니폼 칸(UNIFORM_BUFFER_SIZE), 저장 칸·전체(STORAGE_BUFFER_SIZE), 텍스처 2D 너비·3D 한 변·층 수(TEXTURE_SIZE),
//          타깃 너비(TARGET_SIZE), TLAS capacity(ACCEL_SIZE). 표본 마스크에 없는 수는 supportsFormat 거짓·패스 MULTISAMPLE.
// 찍는 패스는 비움. 판정은 setup 에서 끝나고 passed() 로 알립니다.
#include "yr_gputest.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_log.h"

#include "../../src/core/yr_algorithm.h"
#include <cstdint>
#include "../../src/core/yr_array.h"

namespace yr {
    namespace {
        constexpr uint64_t STORAGE_TRY_MAX = 64ull << 20;   // 저장 버퍼를 실제로 만들어 보는 상한(그 위는 거절 경계만)
        constexpr uint32_t UNIFORM_TRY_MAX = 1u << 20;

        bool powerOfTwo(uint64_t v) { return v != 0 && (v & (v - 1)) == 0; }

        class LimitsBlock final : public GpuTestBlock {
        public:
            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                return o;
            }

            bool setup(PassGraph& target) override {
                (void)target;
                const GfxLimits& l = Graphics::limits();
                print(l);
                minimums(l);
                bufferEdges(l);
                textureEdges(l);
                targetEdges(l);
                accelEdges(l);
                YR_LOG("[limits] %s (%u failures)\n", failures ? "FAILED" : "ok", failures);
                return true;
            }

            bool passed() const override { return failures == 0; }

        private:
            uint32_t failures = 0;

            void expect(bool ok, const char* what) {
                if (!ok) {
                    ++failures;
                    YR_LOG("[limits] FAIL %s (result %u reason %u)\n", what, unsigned(Graphics::lastResult()), unsigned(Graphics::lastReason()));
                }
            }
            /// 마지막 생성이 UNSUPPORTED + reason 인가.
            void expectRefused(bool made, GfxReason reason, const char* what) {
                expect(!made && Graphics::lastResult() == GfxResult::UNSUPPORTED && Graphics::lastReason() == reason, what);
            }

            static void print(const GfxLimits& l) {
                YR_LOG("[limits] storage binding %llu total %llu align %u | uniform binding %u align %u\n",
                    static_cast<unsigned long long>(l.maxStorageBufferBinding), static_cast<unsigned long long>(l.maxStorageBufferTotal),
                    l.minStorageBufferOffsetAlignment, l.maxUniformBufferBinding, l.minUniformBufferOffsetAlignment);
                YR_LOG("[limits] texture 2D %u 3D %u cube %u layers %u | target %u x %u | samples color 0x%x depth 0x%x\n",
                    l.maxTexture2D, l.maxTexture3D, l.maxTextureCube, l.maxTextureArrayLayers, l.maxTargetWidth, l.maxTargetHeight,
                    l.colorSampleCounts, l.depthSampleCounts);
                YR_LOG("[limits] dispatch %u %u %u | workgroup %u %u %u invocations %u shared %u\n",
                    l.maxDispatchGroups[0], l.maxDispatchGroups[1], l.maxDispatchGroups[2],
                    l.maxWorkgroupSize[0], l.maxWorkgroupSize[1], l.maxWorkgroupSize[2], l.maxWorkgroupInvocations, l.maxWorkgroupSharedBytes);
                YR_LOG("[limits] anisotropy %u | vertex attributes %u stride %u | accel instances %u primitives %llu\n",
                    l.maxAnisotropy, l.maxVertexAttributes, l.maxVertexStride, l.maxAccelInstances, static_cast<unsigned long long>(l.maxAccelPrimitives));
            }

            void minimums(const GfxLimits& l) {
                expect(l.maxTexture2D >= 2048 && l.maxTextureCube >= 2048, "texture 2D/cube >= 2048");
                expect(l.maxTexture3D >= 256 && l.maxTextureArrayLayers >= 256, "texture 3D/layers >= 256");
                expect(l.maxUniformBufferBinding >= 16384, "uniform binding >= 16 KiB");
                expect(powerOfTwo(l.minUniformBufferOffsetAlignment), "uniform alignment power of two");
                expect(l.maxTargetWidth >= 2048 && l.maxTargetHeight >= 2048, "target >= 2048");
                expect((l.colorSampleCounts & 1u) && (l.depthSampleCounts & 1u) && !(l.colorSampleCounts & ~0xFu) && !(l.depthSampleCounts & ~0xFu),
                    "sample masks have 1 and only 1/2/4/8");
                expect(l.maxAnisotropy >= 1, "anisotropy >= 1");
                expect(l.maxVertexAttributes >= 16 && l.maxVertexStride >= 255, "vertex attributes >= 16, stride >= 255");
                if (Graphics::supports(GfxFeature::COMPUTE)) {
                    expect(l.maxStorageBufferBinding >= (1ull << 27) && l.maxStorageBufferTotal >= l.maxStorageBufferBinding, "storage binding >= 2^27 <= total");
                    expect(powerOfTwo(l.minStorageBufferOffsetAlignment), "storage alignment power of two");
                    expect(l.maxDispatchGroups[0] >= 65535 && l.maxDispatchGroups[1] >= 65535 && l.maxDispatchGroups[2] >= 65535, "dispatch >= 65535");
                    expect(l.maxWorkgroupSize[0] >= 128 && l.maxWorkgroupSize[1] >= 128 && l.maxWorkgroupSize[2] >= 64
                        && l.maxWorkgroupInvocations >= 128 && l.maxWorkgroupSharedBytes >= 16384, "workgroup minimums");
                }
                else {
                    expect(l.maxStorageBufferBinding == 0 && l.maxStorageBufferTotal == 0 && l.maxDispatchGroups[0] == 0 && l.maxWorkgroupInvocations == 0,
                        "no compute: compute fields are 0");
                }
                if (Graphics::supports(GfxFeature::RAY_QUERY)) {
                    expect(l.maxAccelInstances > 0 && l.maxAccelPrimitives > 0, "ray query: accel fields > 0");
                }
                else {
                    expect(l.maxAccelInstances == 0 && l.maxAccelPrimitives == 0, "no ray query: accel fields are 0");
                }
            }

            void bufferEdges(const GfxLimits& l) {
                {
                    UniformBufferCreationOptions o;
                    o.size = yr::min(l.maxUniformBufferBinding, UNIFORM_TRY_MAX) & ~15u;
                    expect(bool(Graphics::createUniformBuffer(o)), "uniform buffer at the limit (or 1 MiB)");
                    if (uint64_t(l.maxUniformBufferBinding) + 16 <= UINT32_MAX) {
                        o.size = l.maxUniformBufferBinding + 16;
                        expectRefused(bool(Graphics::createUniformBuffer(o)), GfxReason::UNIFORM_BUFFER_SIZE, "uniform buffer over the limit");
                    }
                }
                if (!Graphics::supports(GfxFeature::STORAGE_BUFFER)) { return; }
                StorageBufferCreationOptions o;
                o.fixed = false;   // 처음 내용 없이(갱신 가능, 셰이더는 읽기만)
                o.size = uint32_t(yr::min<uint64_t>(yr::min(l.maxStorageBufferBinding, STORAGE_TRY_MAX), UINT32_MAX) & ~uint64_t(3));
                expect(bool(Graphics::createStorageBuffer(o)), "storage buffer at the binding limit (or 64 MiB)");
                if ((l.maxStorageBufferBinding & ~uint64_t(3)) + 4 <= UINT32_MAX) {
                    o.size = uint32_t((l.maxStorageBufferBinding & ~uint64_t(3)) + 4);   // 크기는 4 의 배수여야 함
                    expectRefused(bool(Graphics::createStorageBuffer(o)), GfxReason::STORAGE_BUFFER_SIZE, "storage buffer binding over the limit");
                }
                // 전체: 동적 칸 256 바이트 × (전체 / 간격 + 1) 칸
                StorageBufferCreationOptions d;
                d.fixed = false;
                d.dynamic = true;
                d.size = 256;
                const uint64_t stride = yr::max<uint64_t>(256, l.minStorageBufferOffsetAlignment);
                const uint64_t count = l.maxStorageBufferTotal / stride + 1;
                if (count <= UINT32_MAX) {
                    d.count = uint32_t(count);
                    expectRefused(bool(Graphics::createStorageBuffer(d)), GfxReason::STORAGE_BUFFER_SIZE, "storage buffer total over the limit");
                }
            }

            void textureEdges(const GfxLimits& l) {
                Array<uint8_t> data(size_t(yr::max({ l.maxTexture2D, l.maxTexture3D, l.maxTextureArrayLayers }) + 1) * 4, 0x80);
                TextureCreationOptions o;
                o.data = data.data();
                o.width = l.maxTexture2D;
                o.height = 1;
                expect(bool(Graphics::createTexture(o)), "2D texture at the width limit");
                o.width = l.maxTexture2D + 1;
                expectRefused(bool(Graphics::createTexture(o)), GfxReason::TEXTURE_SIZE, "2D texture over the width limit");

                TextureCreationOptions v;
                v.type = TextureType::TEXTURE_3D;
                v.format = TextureFormat::R8_UNORM;
                v.data = data.data();
                v.width = l.maxTexture3D;
                v.height = v.depth = 1;
                expect(bool(Graphics::createTexture(v)), "3D texture at the side limit");
                v.width = l.maxTexture3D + 1;
                expectRefused(bool(Graphics::createTexture(v)), GfxReason::TEXTURE_SIZE, "3D texture over the side limit");

                TextureCreationOptions a;
                a.type = TextureType::TEXTURE_2D_ARRAY;
                a.data = data.data();
                a.width = a.height = 1;
                a.arrayLayers = l.maxTextureArrayLayers;
                expect(bool(Graphics::createTexture(a)), "2D array at the layer limit");
                a.arrayLayers = l.maxTextureArrayLayers + 1;
                expectRefused(bool(Graphics::createTexture(a)), GfxReason::TEXTURE_SIZE, "2D array over the layer limit");
            }

            void targetEdges(const GfxLimits& l) {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                o.width = l.maxTargetWidth;
                o.height = 1;
                expect(bool(Graphics::createRenderPass(o)), "render pass at the width limit");
                o.width = l.maxTargetWidth + 1;
                expectRefused(bool(Graphics::createRenderPass(o)), GfxReason::TARGET_SIZE, "render pass over the width limit");
                // 마스크에 없는 표본 수: 어느 포맷도 못 함
                for (uint32_t s = 2; s <= 8; s *= 2) {
                    const bool color = (l.colorSampleCounts & s) != 0;
                    if (!color) {
                        expect(!Graphics::supportsFormat(TextureFormat::RGBA8_UNORM, FormatUsage::COLOR_TARGET, s), "color sample count outside the mask is unsupported");
                        RenderPassCreationOptions m;
                        m.color[0].format = TextureFormat::RGBA8_UNORM;
                        m.width = m.height = 16;
                        m.sampleCount = s;
                        expectRefused(bool(Graphics::createRenderPass(m)), GfxReason::MULTISAMPLE, "render pass with a sample count outside the mask");
                    }
                    if (!(l.depthSampleCounts & s)) {
                        expect(!Graphics::supportsFormat(TextureFormat::D32_FLOAT, FormatUsage::DEPTH_TARGET, s), "depth sample count outside the mask is unsupported");
                    }
                }
            }

            void accelEdges(const GfxLimits& l) {
                if (!Graphics::supports(GfxFeature::RAY_QUERY)) { return; }
                expect(bool(Graphics::createTopLevel(16)), "TLAS with 16 instances");
                if (l.maxAccelInstances < UINT32_MAX) {
                    expectRefused(bool(Graphics::createTopLevel(l.maxAccelInstances + 1)), GfxReason::ACCEL_SIZE, "TLAS over the instance limit");
                }
            }
        };
    }

    GpuTestBlock* createLimitsBlock() { return new LimitsBlock(); }
}
