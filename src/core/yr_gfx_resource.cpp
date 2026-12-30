#include "yr_gfx.h"
#include "yr_device_lost.h"
#include "yr_log.h"

#include <thread>

namespace yr {

    // =====================================================================
    // 결과 (생성 함수는 tick 스레드 전용이라 전역 하나)
    // =====================================================================

    namespace {
        GfxResult lastGfxResult = GfxResult::OK;
        int64_t lastBackendResult = 0;
        GfxReason lastGfxReason = GfxReason::NONE;
    }

    void detail::setGfxResult(GfxResult result, int64_t backend) {
        noteGfxCall();
        lastGfxResult = result;
        lastBackendResult = backend;
        lastGfxReason = GfxReason::NONE;
    }

    void detail::setGfxResult(GfxResult result, GfxReason reason) {
        noteGfxCall();
        lastGfxResult = result;
        lastBackendResult = 0;
        lastGfxReason = reason;
    }

    // tick 스레드. 정적 초기화 스레드와 다를 수 있어(android 는 앱 스레드가 따로) Context 가 init 전에 정합니다.
    namespace {
        std::thread::id gfxTickThread;
    }

    void detail::setGfxTickThread() noexcept { gfxTickThread = std::this_thread::get_id(); }
    bool detail::onGfxTickThread() noexcept { return std::this_thread::get_id() == gfxTickThread; }
    void detail::alertOffTickThread([[maybe_unused]] const char* what) {
        YR_DEBUG_ALERT(what, "called from a graphics recording thread (only the tick thread may; see yr_gfx_resource.h)");
    }

    GfxResult Graphics::lastResult() { return lastGfxResult; }
    int64_t Graphics::backendResult() { return lastBackendResult; }
    GfxReason Graphics::lastReason() { return lastGfxReason; }

    UploadBatch::UploadBatch() { Graphics::beginUploadBatch(); }
    UploadBatch::~UploadBatch() { Graphics::endUploadBatch(); }

    // =====================================================================
    // 포맷
    // =====================================================================

    uint32_t formatBytes(TextureFormat format) {
        // default 를 두지 않아, 포맷을 더하고 여기를 고치지 않으면 clang·GCC 가 경고합니다(-Wswitch). 아래 둘도 같습니다.
        switch(format) {
            case TextureFormat::NONE: return 0;
            case TextureFormat::R8_UNORM: return 1;
            case TextureFormat::RG8_UNORM: return 2;
            case TextureFormat::RGBA8_UNORM:
            case TextureFormat::RGBA8_SRGB:
            case TextureFormat::BGRA8_UNORM:
            case TextureFormat::BGRA8_SRGB:
            case TextureFormat::R32_FLOAT:
            case TextureFormat::D24_UNORM_S8_UINT:
            case TextureFormat::D32_FLOAT: return 4;
            case TextureFormat::RGBA16_FLOAT: return 8;
            case TextureFormat::RG16_FLOAT: return 4;
            case TextureFormat::R32_UINT:
            case TextureFormat::R32_SINT: return 4;
            case TextureFormat::RG32_UINT: return 8;
            case TextureFormat::RGBA32_UINT: return 16;
            case TextureFormat::BC4_UNORM: return 8;
            case TextureFormat::BC7_UNORM:
            case TextureFormat::BC7_SRGB: return 16;
            case TextureFormat::EAC_R11_UNORM: return 8;
            case TextureFormat::ETC2_RGBA8_UNORM:
            case TextureFormat::ETC2_RGBA8_SRGB:
            case TextureFormat::ASTC_4X4_UNORM:
            case TextureFormat::ASTC_4X4_SRGB: return 16;
        }
        YR_DEBUG_ALERT("unknown TextureFormat", static_cast<uint32_t>(format));
        return 0;
    }

    uint32_t formatBlockWidth(TextureFormat format) {
        switch(format) {
            case TextureFormat::NONE: return 0;
            case TextureFormat::RGBA8_UNORM:
            case TextureFormat::RGBA8_SRGB:
            case TextureFormat::BGRA8_UNORM:
            case TextureFormat::BGRA8_SRGB:
            case TextureFormat::R8_UNORM:
            case TextureFormat::RG8_UNORM:
            case TextureFormat::RGBA16_FLOAT:
            case TextureFormat::RG16_FLOAT:
            case TextureFormat::R32_FLOAT:
            case TextureFormat::R32_UINT:
            case TextureFormat::R32_SINT:
            case TextureFormat::RG32_UINT:
            case TextureFormat::RGBA32_UINT:
            case TextureFormat::D24_UNORM_S8_UINT:
            case TextureFormat::D32_FLOAT: return 1;
            case TextureFormat::BC4_UNORM:
            case TextureFormat::BC7_UNORM:
            case TextureFormat::BC7_SRGB:
            case TextureFormat::EAC_R11_UNORM:
            case TextureFormat::ETC2_RGBA8_UNORM:
            case TextureFormat::ETC2_RGBA8_SRGB:
            case TextureFormat::ASTC_4X4_UNORM:
            case TextureFormat::ASTC_4X4_SRGB: return 4;
        }
        YR_DEBUG_ALERT("unknown TextureFormat", static_cast<uint32_t>(format));
        return 0;
    }

    uint32_t formatBlockHeight(TextureFormat format) {
        switch(format) {
            case TextureFormat::NONE: return 0;
            case TextureFormat::RGBA8_UNORM:
            case TextureFormat::RGBA8_SRGB:
            case TextureFormat::BGRA8_UNORM:
            case TextureFormat::BGRA8_SRGB:
            case TextureFormat::R8_UNORM:
            case TextureFormat::RG8_UNORM:
            case TextureFormat::RGBA16_FLOAT:
            case TextureFormat::RG16_FLOAT:
            case TextureFormat::R32_FLOAT:
            case TextureFormat::R32_UINT:
            case TextureFormat::R32_SINT:
            case TextureFormat::RG32_UINT:
            case TextureFormat::RGBA32_UINT:
            case TextureFormat::D24_UNORM_S8_UINT:
            case TextureFormat::D32_FLOAT: return 1;
            case TextureFormat::BC4_UNORM:
            case TextureFormat::BC7_UNORM:
            case TextureFormat::BC7_SRGB:
            case TextureFormat::EAC_R11_UNORM:
            case TextureFormat::ETC2_RGBA8_UNORM:
            case TextureFormat::ETC2_RGBA8_SRGB:
            case TextureFormat::ASTC_4X4_UNORM:
            case TextureFormat::ASTC_4X4_SRGB: return 4;
        }
        YR_DEBUG_ALERT("unknown TextureFormat", static_cast<uint32_t>(format));
        return 0;
    }

    bool detail::checkTextureRegion(TextureFormat format, uint32_t width0, uint32_t height0, uint32_t depth0, uint32_t layers, uint32_t mips, bool volume,
                                    uint32_t layer, uint32_t mip, uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint32_t rowBytes,
                                    uint32_t* rowSize, uint32_t* rows) {
        if(mip >= mips || width == 0 || height == 0) return false;
        const uint32_t w = width0 >> mip > 0 ? width0 >> mip : 1, h = height0 >> mip > 0 ? height0 >> mip : 1;
        const uint32_t slices = volume ? (depth0 >> mip > 0 ? depth0 >> mip : 1) : layers;
        if(layer >= slices) return false;
        // 넘침 없이: x + width ≤ w ⇔ width ≤ w 이고 x ≤ w - width
        if(width > w || x > w - width || height > h || y > h - height) return false;
        const uint32_t bw = formatBlockWidth(format), bh = formatBlockHeight(format), bytes = formatBytes(format);
        if(bw == 0 || bh == 0 || bytes == 0) return false;
        if(x % bw != 0 || y % bh != 0) return false;
        if(width % bw != 0 && x + width != w) return false;
        if(height % bh != 0 && y + height != h) return false;
        const uint64_t size = uint64_t((width + bw - 1) / bw) * bytes;
        if(size > UINT32_MAX || (rowBytes != 0 && rowBytes < size)) return false;
        *rowSize = static_cast<uint32_t>(size);
        *rows = (height + bh - 1) / bh;
        return true;
    }

    bool isCompressedFormat(TextureFormat format) {
        switch(format) {
            case TextureFormat::NONE:
            case TextureFormat::RGBA8_UNORM:
            case TextureFormat::RGBA8_SRGB:
            case TextureFormat::BGRA8_UNORM:
            case TextureFormat::BGRA8_SRGB:
            case TextureFormat::R8_UNORM:
            case TextureFormat::RG8_UNORM:
            case TextureFormat::RGBA16_FLOAT:
            case TextureFormat::RG16_FLOAT:
            case TextureFormat::R32_FLOAT:
            case TextureFormat::R32_UINT:
            case TextureFormat::R32_SINT:
            case TextureFormat::RG32_UINT:
            case TextureFormat::RGBA32_UINT:
            case TextureFormat::D24_UNORM_S8_UINT:
            case TextureFormat::D32_FLOAT: return false;
            case TextureFormat::BC4_UNORM:
            case TextureFormat::BC7_UNORM:
            case TextureFormat::BC7_SRGB:
            case TextureFormat::EAC_R11_UNORM:
            case TextureFormat::ETC2_RGBA8_UNORM:
            case TextureFormat::ETC2_RGBA8_SRGB:
            case TextureFormat::ASTC_4X4_UNORM:
            case TextureFormat::ASTC_4X4_SRGB: return true;
        }
        YR_DEBUG_ALERT("unknown TextureFormat", static_cast<uint32_t>(format));
        return false;
    }

    bool isDepthFormat(TextureFormat format) {
        switch(format) {
            case TextureFormat::NONE:
            case TextureFormat::RGBA8_UNORM:
            case TextureFormat::RGBA8_SRGB:
            case TextureFormat::BGRA8_UNORM:
            case TextureFormat::BGRA8_SRGB:
            case TextureFormat::R8_UNORM:
            case TextureFormat::RG8_UNORM:
            case TextureFormat::RGBA16_FLOAT:
            case TextureFormat::RG16_FLOAT:
            case TextureFormat::R32_FLOAT:
            case TextureFormat::R32_UINT:
            case TextureFormat::R32_SINT:
            case TextureFormat::RG32_UINT:
            case TextureFormat::RGBA32_UINT: return false;
            case TextureFormat::D24_UNORM_S8_UINT:
            case TextureFormat::D32_FLOAT: return true;
            case TextureFormat::BC4_UNORM:
            case TextureFormat::BC7_UNORM:
            case TextureFormat::BC7_SRGB:
            case TextureFormat::EAC_R11_UNORM:
            case TextureFormat::ETC2_RGBA8_UNORM:
            case TextureFormat::ETC2_RGBA8_SRGB:
            case TextureFormat::ASTC_4X4_UNORM:
            case TextureFormat::ASTC_4X4_SRGB: return false;
        }
        YR_DEBUG_ALERT("unknown TextureFormat", static_cast<uint32_t>(format));
        return false;
    }

    bool hasStencil(TextureFormat format) {
        switch(format) {
            case TextureFormat::NONE:
            case TextureFormat::RGBA8_UNORM:
            case TextureFormat::RGBA8_SRGB:
            case TextureFormat::BGRA8_UNORM:
            case TextureFormat::BGRA8_SRGB:
            case TextureFormat::R8_UNORM:
            case TextureFormat::RG8_UNORM:
            case TextureFormat::RGBA16_FLOAT:
            case TextureFormat::RG16_FLOAT:
            case TextureFormat::R32_FLOAT:
            case TextureFormat::R32_UINT:
            case TextureFormat::R32_SINT:
            case TextureFormat::RG32_UINT:
            case TextureFormat::RGBA32_UINT:
            case TextureFormat::D32_FLOAT: return false;
            case TextureFormat::D24_UNORM_S8_UINT: return true;
            case TextureFormat::BC4_UNORM:
            case TextureFormat::BC7_UNORM:
            case TextureFormat::BC7_SRGB:
            case TextureFormat::EAC_R11_UNORM:
            case TextureFormat::ETC2_RGBA8_UNORM:
            case TextureFormat::ETC2_RGBA8_SRGB:
            case TextureFormat::ASTC_4X4_UNORM:
            case TextureFormat::ASTC_4X4_SRGB: return false;
        }
        YR_DEBUG_ALERT("unknown TextureFormat", static_cast<uint32_t>(format));
        return false;
    }

    ShaderBaseType formatBaseType(TextureFormat format) {
        switch(format) {
            case TextureFormat::R32_UINT:
            case TextureFormat::RG32_UINT:
            case TextureFormat::RGBA32_UINT: return ShaderBaseType::UINT;
            case TextureFormat::R32_SINT: return ShaderBaseType::INT;
            default: return ShaderBaseType::FLOAT;
        }
    }
}
