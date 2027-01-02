// 헤어 보드의 물들인 머리(hb_dye.h).
#include "hb_dye.h"
#include "../../src/core/yr_gfx.h"
#include "hb_dye_frag_yrsh.h"
#include "hb_dye_side_frag_yrsh.h"
#include "hb_dye_clump_frag_yrsh.h"
#include "hb_dye_clump_side_frag_yrsh.h"
#include "hb_dye_band_frag_yrsh.h"

namespace yr::hb {

    bool Dye::create() {
        const ShaderModule strand = Graphics::createShaderModule({ hb_dye_frag_yrsh, hb_dye_frag_yrsh_size });
        const ShaderModule side = Graphics::createShaderModule({ hb_dye_side_frag_yrsh, hb_dye_side_frag_yrsh_size });
        const ShaderModule clump = Graphics::createShaderModule({ hb_dye_clump_frag_yrsh, hb_dye_clump_frag_yrsh_size });
        const ShaderModule clumpSide = Graphics::createShaderModule({ hb_dye_clump_side_frag_yrsh, hb_dye_clump_side_frag_yrsh_size });
        const ShaderModule band = Graphics::createShaderModule({ hb_dye_band_frag_yrsh, hb_dye_band_frag_yrsh_size });
        if (!strand || !side || !clump || !clumpSide || !band) { return false; }
        // 어두운 쪽은 보랏빛, 밝은 쪽은 따뜻하게. 끝에서만 흰빛을 더함(알파).
        constexpr uint32_t WIDTH = 64;
        uint8_t pixels[WIDTH * 4];
        for (uint32_t i = 0; i < WIDTH; ++i) {
            const float t = float(i) / float(WIDTH - 1), white = t > 0.8f ? (t - 0.8f) * 5.0f : 0.0f;
            pixels[i * 4] = uint8_t(255.0f * (0.26f + 0.62f * t));
            pixels[i * 4 + 1] = uint8_t(255.0f * (0.20f + 0.64f * t));
            pixels[i * 4 + 2] = uint8_t(255.0f * (0.36f + 0.42f * t));
            pixels[i * 4 + 3] = uint8_t(255.0f * white * white);
        }
        TextureCreationOptions to;
        to.width = WIDTH;
        to.height = 1;
        to.data = pixels;
        ramp = Graphics::createTexture(to);
        if (!ramp) { return false; }
        const Texture* one[1] = { &ramp };
        ShaderResourceSetCreationOptions so;
        so.shader = &strand;
        so.set = 2;
        so.textures = one;
        so.textureCount = 1;
        const ShaderResourceSet set = Graphics::createShaderResourceSet(so);
        if (!set) { return false; }
        HairMaterialOptions o;
        o.strand = &strand;
        o.strandSide = &side;
        o.clump = &clump;
        o.clumpSide = &clumpSide;
        o.band = &band;
        o.set = &set;
        return material.create(o);
    }

    void Dye::apply(HairView* view, const vec3& color, float from, float streaks) {
        view->material = &material;
        view->custom[0] = vec4(color, from);
        view->custom[1] = vec4(streaks, 0.0f, 0.0f, 0.0f);
    }
}
