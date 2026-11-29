// 자원 표가 없는 백엔드(D3D11·GL 4.6·GLES 3.0·WebGL 2·WebGPU)가 링크하는 빈 정의입니다(yr_gfx_resource.h 의 자원 표 절, spec-34 IBc).
// supports(TEXTURE_TABLE) 가 늘 거짓이고 생성은 UNSUPPORTED(NOT_IMPLEMENTED)입니다(축 7 (가) — D3D11 SM 5.0 은 배열 번호가 리터럴만, GLES 3.0·WebGL2
// 샘플러 배열은 상수 번호만, WebGPU 코어에 없음, GL ARB_bindless_texture 는 「남은 것」). 윗단은 세트 판 셰이더로 그립니다.
// 생성이 모두 실패하므로 비어 있지 않은 핸들이 생기지 않고, 핸들 멤버 함수는 불릴 일이 없습니다.

#include "../core/yr_gfx.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_log.h"

namespace yr {

    TextureTable Graphics::createTextureTable(const TextureTableCreationOptions&) {
        detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::NOT_IMPLEMENTED);
        return {};
    }

    // 아래는 비어 있지 않은 핸들에서만 불리므로 닿지 않습니다(빈 핸들의 질의는 0).
    void TextureTable::disposeValue() { YR_DEBUG_ALERT("unreachable"); }
    uint32_t TextureTable::slotCount() const { return 0; }
    uint32_t TextureTable::add(const Texture&) { YR_DEBUG_ALERT("unreachable"); return NO_SLOT; }
    void TextureTable::replace(uint32_t, const Texture&) { YR_DEBUG_ALERT("unreachable"); }
    void TextureTable::remove(uint32_t) { YR_DEBUG_ALERT("unreachable"); }

    void RenderPass::bindTable(uint32_t, const TextureTable&) { YR_DEBUG_ALERT("RenderPass::bindTable: no texture table on this backend"); }
    void ComputePass::bindTable(uint32_t, const TextureTable&) { YR_DEBUG_ALERT("ComputePass::bindTable: no texture table on this backend"); }
}
