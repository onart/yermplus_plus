// 복사·읽기(spec-04n G8)를 아직 구현하지 않은 백엔드가 링크하는 빈 정의입니다(yr_gfx_resource.h 의 복사·읽기 절, yr_gfx_pass.h 의 복사 노드).
// 받는 쪽 생성은 모두 UNSUPPORTED(NOT_IMPLEMENTED)로 실패하므로 비어 있지 않은 CopyTarget 이 생기지 않고(그래서 PassGraph 의 일회성 복사
// 요청도 쌓이지 않음), 핸들 멤버 함수·복사 원시 함수는 불릴 일이 없습니다. 읽기는 다음 펌프에서 실패로 콜백을 한 번 부릅니다.
// 복사 노드는 콜백을 부르지 않습니다. 백엔드가 복사·읽기를 구현하면 그 백엔드의 sources.cmake 에서 이 파일을 뺍니다.

#include "../core/yr_gfx.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_log.h"

namespace yr {

    namespace {
        CopyTarget notImplemented() {
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::NOT_IMPLEMENTED);
            return {};
        }

        ReadbackTicket failNotImplemented(ReadbackCallback callback, void* user) {
            YR_GFX_TICK_ONLY(ReadbackTicket{});
            detail::setGfxResult(GfxResult::UNSUPPORTED, GfxReason::NOT_IMPLEMENTED);
            return detail::failReadback(callback, user, GfxResult::UNSUPPORTED);
        }
    }

    CopyTarget Graphics::createColorCopyTarget(const RenderPass&, uint32_t, CopyTargetKind, uint32_t, uint32_t) { return notImplemented(); }
    CopyTarget Graphics::createDepthCopyTarget(const RenderPass&, CopyTargetKind, uint32_t, uint32_t) { return notImplemented(); }
    CopyTarget Graphics::createCopyTarget(const Texture&, CopyTargetKind, uint32_t, uint32_t) { return notImplemented(); }
    CopyTarget Graphics::createCopyTarget(const StorageBuffer&, uint64_t) { return notImplemented(); }

    ReadbackTicket Graphics::readback(const CopyTarget&, ReadbackCallback callback, void* user) {
        return failNotImplemented(callback, user);
    }
    ReadbackTicket Graphics::readback(const Texture&, uint32_t, uint32_t, uint32_t, uint32_t, ReadbackCallback callback, void* user) {
        return failNotImplemented(callback, user);
    }
    ReadbackTicket Graphics::readback(const StorageBuffer&, uint64_t, uint64_t, ReadbackCallback callback, void* user) {
        return failNotImplemented(callback, user);
    }

    void detail::pollReadbacks() {}

    void TransferGraph::execute() {}

    // 아래는 비어 있지 않은 핸들·기록 중인 복사 패스에서만 불리므로 닿지 않습니다.
    void CopyTarget::disposeValue() { YR_DEBUG_ALERT("unreachable"); }
    CopyTargetKind CopyTarget::kind() const { YR_DEBUG_ALERT("unreachable"); return CopyTargetKind::BUFFER; }
    TextureFormat CopyTarget::format() const { YR_DEBUG_ALERT("unreachable"); return TextureFormat::NONE; }
    uint32_t CopyTarget::width() const { YR_DEBUG_ALERT("unreachable"); return 0; }
    uint32_t CopyTarget::height() const { YR_DEBUG_ALERT("unreachable"); return 0; }
    uint64_t CopyTarget::size() const { YR_DEBUG_ALERT("unreachable"); return 0; }
    Texture CopyTarget::texture() const { YR_DEBUG_ALERT("unreachable"); return {}; }

    void TransferPass::copyColor(const RenderPass&, uint32_t, const CopyTarget&, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void TransferPass::copyDepth(const RenderPass&, const CopyTarget&, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void TransferPass::copy(const Texture&, const CopyTarget&, uint32_t, uint32_t) { YR_DEBUG_ALERT("unreachable"); }
    void TransferPass::copy(const StorageBuffer&, const CopyTarget&, uint64_t) { YR_DEBUG_ALERT("unreachable"); }
}
