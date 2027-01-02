// 헤어의 색(yr_hair_material.h, spec-33). 파이프라인은 HairBatch::draw 가 만듭니다.
#include "yr_hair_material.h"
#include "../core/yr_log.h"

namespace yr {
    bool HairMaterial::create(const HairMaterialOptions& o) {
        const ShaderModule* const given[PART_COUNT] = { o.head, o.scalp, o.strand, o.strandSide, o.band, o.clump, o.clumpSide, o.lock, o.lockSide };
        for (uint32_t i = 0; i < PART_COUNT; ++i) {
            if (given[i] ? !*given[i] : i == STRAND) { YR_DEBUG_ALERT("HairMaterial::create: 없거나 빈 셰이더", i); return false; }
        }
        if (o.set && !*o.set) { YR_DEBUG_ALERT("HairMaterial::create: 빈 세트"); return false; }
        for (uint32_t i = 0; i < PART_COUNT; ++i) { shaders[i] = given[i] ? *given[i] : ShaderModule(); }
        resources = o.set ? *o.set : ShaderResourceSet();
        pipelines.clear();
        return true;
    }
}
