#include "yr_shader_blob.h"

#include "../core/yr_log.h"

namespace yr {

    namespace {
        /// [offset, offset + bytes) 가 파일 안이고 4바이트 정렬인지.
        bool inFile(uint32_t offset, uint64_t bytes, uint32_t fileSize) {
            return offset % 4 == 0 && static_cast<uint64_t>(offset) + bytes <= fileSize;
        }
    }

    ShaderBlob::Result ShaderBlob::open(const void* data, size_t size, ShaderBlob* out) {
        // 머리를 제자리에서 읽으므로 바이트는 4바이트 정렬이어야 합니다(임베드 배열은 alignas(8), 할당자는 그 이상).
        if(!data || reinterpret_cast<uintptr_t>(data) % 4 != 0) { return Result::CORRUPT; }
        if(size < sizeof(ShaderFileHeader)) { return Result::TRUNCATED; }
        const ShaderFileHeader* h = static_cast<const ShaderFileHeader*>(data);
        if(h->magic != SHADER_FILE_MAGIC) { return Result::BAD_MAGIC; }
        if(h->version != SHADER_FILE_VERSION) { return Result::BAD_VERSION; }
        if(h->resourceOrderHash != SHADER_RESOURCE_ORDER_HASH) { return Result::ORDER_MISMATCH; }
        if(h->fileSize != size) { return Result::TRUNCATED; }
        if(h->stage >= SHADER_STAGE_COUNT) { return Result::CORRUPT; }
        if(h->flags & ~(SHADER_FLAG_RAY_QUERY | SHADER_FLAG_INPUT_MULTISAMPLE | SHADER_FLAG_STRIPPED | SHADER_FLAG_KEPT_MASK)) { return Result::CORRUPT; }
        if(!(h->flags & SHADER_FLAG_STRIPPED) && (h->flags & SHADER_FLAG_KEPT_MASK)) { return Result::CORRUPT; }
        if(h->inputAttachmentMask != 0 && (h->inputAttachmentSet >= SHADER_SET_COUNT || h->inputAttachmentMask >= (SHADER_INPUT_DEPTH_BIT << 1))) { return Result::CORRUPT; }
        if(!inFile(h->vertexInputOffset, uint64_t(h->vertexInputCount) * sizeof(ShaderVertexInput), h->fileSize)) { return Result::CORRUPT; }
        if(!inFile(h->combinedPairOffset, uint64_t(h->combinedPairCount) * sizeof(ShaderCombinedPair), h->fileSize)) { return Result::CORRUPT; }
        for(const ShaderBlobRange& b : h->blobs) {
            if(b.size == 0) { continue; }
            if(b.offset < sizeof(ShaderFileHeader) || !inFile(b.offset, b.size, h->fileSize)) { return Result::CORRUPT; }
        }
        // 텍스트 블롭은 끝에 NUL 이 있어야 합니다(size 바로 뒤 한 바이트).
        const uint8_t* bytes = static_cast<const uint8_t*>(data);
        for(ShaderTarget t : { ShaderTarget::GLSL, ShaderTarget::ESSL, ShaderTarget::WGSL, ShaderTarget::ESSL_FETCH }) {
            const ShaderBlobRange& b = h->blobs[static_cast<uint32_t>(t)];
            if(b.size == 0) { continue; }
            if(uint64_t(b.offset) + b.size + 1 > h->fileSize || bytes[b.offset + b.size] != 0) { return Result::CORRUPT; }
        }
        out->data_ = bytes;
        out->header_ = h;
        return Result::OK;
    }

    ShaderStage ShaderBlob::stage() const { return static_cast<ShaderStage>(header_->stage); }

    uint64_t ShaderBlob::contentHash() const {
        return (uint64_t(header_->contentHashHigh) << 32) | header_->contentHashLow;
    }

    uint32_t ShaderBlob::pushConstantSize() const { return header_->pushConstantSize; }

    uint32_t ShaderBlob::inputAttachmentSet() const { return header_->inputAttachmentSet; }

    uint32_t ShaderBlob::inputAttachmentMask() const { return header_->inputAttachmentMask; }

    bool ShaderBlob::rayQuery() const { return (header_->flags & SHADER_FLAG_RAY_QUERY) != 0; }

    bool ShaderBlob::inputMultisample() const { return (header_->flags & SHADER_FLAG_INPUT_MULTISAMPLE) != 0; }

    const ShaderSetLayout* ShaderBlob::setLayout(uint32_t set) const {
        if(set >= SHADER_SET_COUNT) {
            YR_DEBUG_ALERT("setLayout: 세트 범위 밖", set);
            return nullptr;
        }
        return &header_->sets[set];
    }

    const void* ShaderBlob::code(ShaderTarget target, size_t* size) const {
        uint32_t i = static_cast<uint32_t>(target);
        if(i >= SHADER_TARGET_COUNT) {
            YR_DEBUG_ALERT("code: 열거형 밖의 ShaderTarget", i);
            *size = 0;
            return nullptr;
        }
        const ShaderBlobRange& b = header_->blobs[i];
        *size = b.size;
        return b.size ? data_ + b.offset : nullptr;
    }

    bool ShaderBlob::hasCode(ShaderTarget target) const {
        size_t size;
        return code(target, &size) != nullptr;
    }

    bool ShaderBlob::stripped(ShaderTarget target) const {
        const uint32_t i = static_cast<uint32_t>(target);
        if(i >= SHADER_TARGET_COUNT) {
            YR_DEBUG_ALERT("stripped: 열거형 밖의 ShaderTarget", i);
            return false;
        }
        return (header_->flags & SHADER_FLAG_STRIPPED) && !(header_->flags & (1u << (SHADER_FLAG_KEPT_SHIFT + i)));
    }

    const ShaderVertexInput* ShaderBlob::vertexInputs(uint32_t* count) const {
        *count = header_->vertexInputCount;
        return reinterpret_cast<const ShaderVertexInput*>(data_ + header_->vertexInputOffset);
    }

    const ShaderCombinedPair* ShaderBlob::combinedPairs(uint32_t* count) const {
        *count = header_->combinedPairCount;
        return reinterpret_cast<const ShaderCombinedPair*>(data_ + header_->combinedPairOffset);
    }
}
