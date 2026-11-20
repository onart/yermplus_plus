#include "yr_material.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"

#include <utility>

namespace yr {
    bool Material::setPass(ScenePass kind, const PipelineCreationOptions& opts) {
        if (!kind.isValid()) { YR_DEBUG_ALERT("Material::setPass: 빈 종류"); return false; }
        if (!opts.vertexShader || !*opts.vertexShader) { YR_DEBUG_ALERT("Material::setPass: 정점 셰이더 없음", kind.index()); return false; }
        if ((opts.vertexAttributeCount && !opts.vertexAttributes) || (opts.instanceAttributeCount && !opts.instanceAttributes)) {
            YR_DEBUG_ALERT("Material::setPass: 속성 개수가 있는데 배열이 없음", kind.index());
            return false;
        }
        Recipe& r = recipes[kind.index()];
        r.vertexAttributes.assign(opts.vertexAttributes, opts.vertexAttributeCount);
        r.instanceAttributes.assign(opts.instanceAttributes, opts.instanceAttributeCount);
        r.vertexShader = *opts.vertexShader;
        r.fragmentShader = opts.fragmentShader ? *opts.fragmentShader : ShaderModule();
        r.opts = opts;
        r.opts.vertexAttributes = r.vertexAttributes.data();
        r.opts.instanceAttributes = r.instanceAttributes.data();
        r.opts.vertexShader = &r.vertexShader;
        r.opts.fragmentShader = opts.fragmentShader ? &r.fragmentShader : nullptr;
        r.opts.targets = TargetLayout();
        r.srgbFragmentShader = ShaderModule();
        r.clusterVertexShader = ShaderModule();
        r.clusterFragmentShader = ShaderModule();
        r.clusterSrgbFragmentShader = ShaderModule();
        r.rayQuery = false;
        r.probe = false;
        r.rayMask = false;
        r.screenSpace = BitFlags<LitScreenSpace>();
        r.cache.clear();
        r.present = true;
        return true;
    }

    bool Material::setSrgbFragmentShader(ScenePass kind, const ShaderModule* fragment) {
        if (!kind.isValid()) { YR_DEBUG_ALERT("Material::setSrgbFragmentShader: 빈 종류"); return false; }
        Recipe& r = recipes[kind.index()];
        if (!r.present) { YR_DEBUG_ALERT("Material::setSrgbFragmentShader: 조리법이 없는 종류", kind.index()); return false; }
        r.srgbFragmentShader = fragment ? *fragment : ShaderModule();
        r.cache.clear();
        return true;
    }

    bool Material::setLightClusterShaders(ScenePass kind, const ShaderModule* vertex, const ShaderModule* fragment, const ShaderModule* srgbFragment) {
        if (!kind.isValid()) { YR_DEBUG_ALERT("Material::setLightClusterShaders: 빈 종류"); return false; }
        Recipe& r = recipes[kind.index()];
        if (!r.present) { YR_DEBUG_ALERT("Material::setLightClusterShaders: 조리법이 없는 종류", kind.index()); return false; }
        const bool on = fragment && *fragment;
        r.clusterVertexShader = on && vertex ? *vertex : ShaderModule();
        r.clusterFragmentShader = on ? *fragment : ShaderModule();
        r.clusterSrgbFragmentShader = on && srgbFragment ? *srgbFragment : ShaderModule();
        r.cache.clear();
        return true;
    }

    bool Material::setCullMode(ScenePass kind, Culling mode) {
        if (!kind.isValid()) { YR_DEBUG_ALERT("Material::setCullMode: 빈 종류"); return false; }
        if (uint32_t(mode) > uint32_t(Culling::ALL)) { YR_DEBUG_ALERT("Material::setCullMode: 열거형 밖", uint32_t(mode)); return false; }
        Recipe& r = recipes[kind.index()];
        if (!r.present) { YR_DEBUG_ALERT("Material::setCullMode: 조리법이 없는 종류", kind.index()); return false; }
        if (r.opts.cullMode == mode) { return true; }
        r.opts.cullMode = mode;
        r.cache.clear();
        return true;
    }

    void Material::clearPass(ScenePass kind) {
        if (!kind.isValid()) { YR_DEBUG_ALERT("Material::clearPass: 빈 종류"); return; }
        Recipe& r = recipes[kind.index()];
        r.vertexAttributes.clear();
        r.instanceAttributes.clear();
        r.vertexShader = ShaderModule();
        r.fragmentShader = ShaderModule();
        r.srgbFragmentShader = ShaderModule();
        r.clusterVertexShader = ShaderModule();
        r.clusterFragmentShader = ShaderModule();
        r.clusterSrgbFragmentShader = ShaderModule();
        r.opts = PipelineCreationOptions();
        r.cache.clear();
        r.present = false;
        r.rayQuery = false;
        r.probe = false;
        r.rayMask = false;
        r.screenSpace = BitFlags<LitScreenSpace>();
    }

    bool Material::setRayQueryViewSet(ScenePass kind, bool on) {
        if (!kind.isValid()) { YR_DEBUG_ALERT("Material::setRayQueryViewSet: 빈 종류"); return false; }
        Recipe& r = recipes[kind.index()];
        if (!r.present) { YR_DEBUG_ALERT("Material::setRayQueryViewSet: 조리법이 없는 종류", kind.index()); return false; }
        r.rayQuery = on;
        return true;
    }

    bool Material::setProbeViewSet(ScenePass kind, bool on) {
        if (!kind.isValid()) { YR_DEBUG_ALERT("Material::setProbeViewSet: 빈 종류"); return false; }
        Recipe& r = recipes[kind.index()];
        if (!r.present) { YR_DEBUG_ALERT("Material::setProbeViewSet: 조리법이 없는 종류", kind.index()); return false; }
        r.probe = on;
        return true;
    }

    bool Material::setScreenSpaceViewSet(ScenePass kind, BitFlags<LitScreenSpace> effects) {
        if (!kind.isValid()) { YR_DEBUG_ALERT("Material::setScreenSpaceViewSet: 빈 종류"); return false; }
        Recipe& r = recipes[kind.index()];
        if (!r.present) { YR_DEBUG_ALERT("Material::setScreenSpaceViewSet: 조리법이 없는 종류", kind.index()); return false; }
        if (effects.bits() > 3u) { YR_DEBUG_ALERT("Material::setScreenSpaceViewSet: 모르는 효과", effects.bits()); return false; }
        r.screenSpace = effects;
        return true;
    }

    bool Material::setRayShadowMaskViewSet(ScenePass kind, bool on) {
        if (!kind.isValid()) { YR_DEBUG_ALERT("Material::setRayShadowMaskViewSet: 빈 종류"); return false; }
        Recipe& r = recipes[kind.index()];
        if (!r.present) { YR_DEBUG_ALERT("Material::setRayShadowMaskViewSet: 조리법이 없는 종류", kind.index()); return false; }
        r.rayMask = on;
        return true;
    }

    bool Material::prepare(ScenePass kind, const TargetLayout& layout, bool clustered) {
        if (!kind.isValid()) { YR_DEBUG_ALERT("Material::prepare: 빈 종류"); return false; }
        Recipe& r = recipes[kind.index()];
        if (!r.present) { return false; }   // 조리법이 없는 종류에서는 그리지 않음(정상)
        const bool variant = clustered && r.clusterFragmentShader;
        for (const Cached& c : r.cache) {
            if (c.layout == layout && c.clustered == variant) { return static_cast<bool>(c.pipeline); }
        }
        r.opts.targets = layout;
        const bool srgb = layout.color[0] == TextureFormat::RGBA8_SRGB || layout.color[0] == TextureFormat::BGRA8_SRGB;
        const ShaderModule* const vertex = r.opts.vertexShader;
        const ShaderModule* const fragment = r.opts.fragmentShader;
        if (variant) {
            if (r.clusterVertexShader) { r.opts.vertexShader = &r.clusterVertexShader; }
            r.opts.fragmentShader = srgb && r.clusterSrgbFragmentShader ? &r.clusterSrgbFragmentShader : &r.clusterFragmentShader;
        }
        else if (srgb && r.srgbFragmentShader) { r.opts.fragmentShader = &r.srgbFragmentShader; }
        Pipeline p = Graphics::createPipeline(r.opts);
        r.opts.vertexShader = vertex;
        r.opts.fragmentShader = fragment;
        if (!p) {
            // 디바이스가 없거나 잃었으면 기억하지 않고 다음에 다시 시도합니다. 그 밖의 실패는 기억해 (종류, 배치)마다 한 번만 알립니다.
            if (Graphics::lastResult() == GfxResult::DEVICE_LOST) { return false; }
            YR_DEBUG_ALERT("Material::prepare: 파이프라인을 만들지 못함", kind.index(), static_cast<uint32_t>(Graphics::lastResult()));
        }
        r.cache.pushBack({ layout, variant, std::move(p) });
        return static_cast<bool>(r.cache.back().pipeline);
    }

    const Pipeline* Material::pipeline(ScenePass kind, const TargetLayout& layout, bool clustered) const {
        if (!kind.isValid()) { YR_DEBUG_ALERT("Material::pipeline: 빈 종류"); return nullptr; }
        const Recipe& r = recipes[kind.index()];
        const bool variant = clustered && r.clusterFragmentShader;
        for (const Cached& c : r.cache) {
            if (c.layout == layout && c.clustered == variant) { return c.pipeline ? &c.pipeline : nullptr; }
        }
        return nullptr;
    }
}
