#ifndef YR_GFX_RECIPE_H_
#define YR_GFX_RECIPE_H_

#include <cstdint>
#include "../core/yr_array.h"
#include "../core/yr_gfx.h"
#include "../core/yr_gfx_resource.h"

namespace yr::detail {

    /// 잃은 디바이스의 자원을 제자리에 다시 만들 재료(spec-62 3·4단계). DeviceLostPolicy::RECREATE 일 때 백엔드의 생성 함수가 객체에
    /// 매달아 두고(detail::keepsForRestore), reviveGraphicsObjects 가 order 가 작은 것부터 remake 를 부릅니다. tick 스레드 전용입니다.
    class GfxRecipe {
    public:
        static constexpr int ORDERS = 2;
        explicit GfxRecipe(int order) : order(order) {}
        virtual ~GfxRecipe() = default;
        GfxRecipe(const GfxRecipe&) = delete;
        GfxRecipe& operator=(const GfxRecipe&) = delete;
        /// 같은 것을 새로 만들어 lost 안으로 옮깁니다. 만들지 못하면 false(lost 는 잃은 채로).
        virtual bool remake(GfxObject* lost) const = 0;
        const int order;   // 0 재료(셰이더·텍스처), 1 그것으로 만드는 것(파이프라인)
    };

    class ShaderRecipe final : public GfxRecipe {
    public:
        explicit ShaderRecipe(const ShaderModuleCreationOptions& o) : GfxRecipe(0) { bytes.assign(static_cast<const uint8_t*>(o.data), o.size); }
        bool remake(GfxObject* lost) const override {
            ShaderModuleCreationOptions o;
            o.data = bytes.data();
            o.size = bytes.size();
            const ShaderModule fresh = Graphics::createShaderModule(o);
            return fresh && moveIntoLost(lost, fresh.get());
        }
    private:
        Array<uint8_t> bytes;
    };

    /// 엔진·앱이 기본값으로 쓰는 아주 작은 텍스처(흰 1×1 등). 큰 것은 사본을 쥐지 않고 주인이 Texture::recreate 로 다시 채웁니다.
    class SmallTextureRecipe final : public GfxRecipe {
    public:
        static constexpr uint32_t MAX_BYTES = 256;
        /// 내용이 데이터에서만 오고(밉 하나·2D·고칠 수 없음) MAX_BYTES 이하인가.
        static bool fits(const TextureCreationOptions& o) {
            return o.data && o.type == TextureType::TEXTURE_2D && o.mipLevels == 1 && !o.storage && !o.renderTarget && !o.updatable
                && !isCompressedFormat(o.format) && uint64_t(o.width) * o.height * formatBytes(o.format) <= MAX_BYTES;
        }
        explicit SmallTextureRecipe(const TextureCreationOptions& o) : GfxRecipe(0), options(o) {
            pixels.assign(static_cast<const uint8_t*>(o.data), size_t(o.width) * o.height * formatBytes(o.format));
            options.data = pixels.data();
        }
        bool remake(GfxObject* lost) const override {
            const Texture fresh = Graphics::createTexture(options);
            return fresh && moveIntoLost(lost, fresh.get());
        }
    private:
        TextureCreationOptions options;
        Array<uint8_t> pixels;
    };

    /// 처음 데이터 없이 만든 텍스처(저장 텍스처·패스가 쓰는 렌더 타깃 텍스처). 내용은 GPU 가 쓴 것이라 돌아오지 않습니다(저장 텍스처는 0).
    class BlankTextureRecipe final : public GfxRecipe {
    public:
        explicit BlankTextureRecipe(const TextureCreationOptions& o) : GfxRecipe(0), options(o) {}
        bool remake(GfxObject* lost) const override {
            const Texture fresh = Graphics::createTexture(options);
            return fresh && moveIntoLost(lost, fresh.get());
        }
    private:
        TextureCreationOptions options;
    };

    /// 셰이더 모듈의 참조를 쥐므로, 앱이 모듈 핸들을 놓아도 다시 만들 수 있습니다.
    class PipelineRecipe final : public GfxRecipe {
    public:
        explicit PipelineRecipe(const PipelineCreationOptions& o) : GfxRecipe(1), options(o) {
            vertexAttributes.assign(o.vertexAttributes, o.vertexAttributeCount);
            instanceAttributes.assign(o.instanceAttributes, o.instanceAttributeCount);
            options.vertexAttributes = vertexAttributes.data();
            options.instanceAttributes = instanceAttributes.data();
            if(o.vertexShader) {
                vertexShader = *o.vertexShader;
                options.vertexShader = &vertexShader;
            }
            if(o.fragmentShader) {
                fragmentShader = *o.fragmentShader;
                options.fragmentShader = &fragmentShader;
            }
        }
        bool remake(GfxObject* lost) const override {
            const Pipeline fresh = Graphics::createPipeline(options);
            return fresh && moveIntoLost(lost, fresh.get());
        }
    private:
        PipelineCreationOptions options;
        Array<VertexAttribute> vertexAttributes, instanceAttributes;
        ShaderModule vertexShader, fragmentShader;
    };

    class ComputePipelineRecipe final : public GfxRecipe {
    public:
        explicit ComputePipelineRecipe(const ComputePipelineCreationOptions& o) : GfxRecipe(1), shader(*o.computeShader) {}
        bool remake(GfxObject* lost) const override {
            ComputePipelineCreationOptions o;
            o.computeShader = &shader;
            const ComputePipeline fresh = Graphics::createComputePipeline(o);
            return fresh && moveIntoLost(lost, fresh.get());
        }
    private:
        ShaderModule shader;
    };
}

#endif // YR_GFX_RECIPE_H_
