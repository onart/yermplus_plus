#include "yr_ktx2.h"
#include "yr_gfx.h"
#include "yr_log.h"

#include <zstd/zstd.h>

#if defined(YR_TEXTURE_TRANSCODE)   // YERM_TEXTURE_TRANSCODE 를 끄면 RAW 만 읽음
// basisu 헤더는 원본 그대로 둡니다(yr_font.cpp 와 같이 이 include 에서만 경고를 끔).
#if defined(_MSC_VER) && !defined(__clang__)
#   pragma warning(push, 0)
#   pragma warning(disable: 4828)
#elif defined(__clang__) || defined(__GNUC__)
#   pragma GCC diagnostic push
#   pragma GCC diagnostic ignored "-Wall"
#   pragma GCC diagnostic ignored "-Wextra"
#endif
#include "../../externals/basisu/transcoder/basisu_transcoder.h"
#if defined(_MSC_VER) && !defined(__clang__)
#   pragma warning(pop)
#elif defined(__clang__) || defined(__GNUC__)
#   pragma GCC diagnostic pop
#endif
#endif // YR_TEXTURE_TRANSCODE

#include "yr_algorithm.h"
#include <cstring>
#include <iterator>
#include <utility>

// KTX2 규격(Khronos KTX 2.0)의 자리:
//   머리 80 바이트: 식별자 12, vkFormat, typeSize, pixelWidth, pixelHeight, pixelDepth, layerCount, faceCount, levelCount,
//                   supercompressionScheme(각 u32), dfdByteOffset·dfdByteLength(u32), kvdByteOffset·kvdByteLength(u32),
//                   sgdByteOffset·sgdByteLength(u64).
//   레벨 색인: levelCount(0 이면 1) × { byteOffset, byteLength, uncompressedByteLength }(u64).
//   DFD: dfdTotalSize(u32) + 기본 기술 블록(색 모델 = 바이트 12, 전달 함수 = 바이트 14, 표본 = 바이트 24 부터 16 바이트씩).
//   레벨 안은 층 × 면의 영상이 틈 없이 이어집니다(행 패딩 없음).
//   BasisLZ 전역 자료: 머리 20 바이트(끝점 수 u16, 선택자 수 u16, 끝점·선택자·표·확장 바이트 수 u32) + 영상마다 20 바이트
//   { 플래그, RGB 조각 자리·길이, 알파 조각 자리·길이 }(자리는 그 레벨 처음부터) + 끝점·선택자·표 자료. 영상 순서는 레벨·층·면.

namespace yr {

    namespace {
        constexpr uint8_t KTX2_ID[12] = { 0xAB, 'K', 'T', 'X', ' ', '2', '0', 0xBB, '\r', '\n', 0x1A, '\n' };
        constexpr uint32_t HEADER_BYTES = 80;
        constexpr uint32_t SS_NONE = 0, SS_BASISLZ = 1, SS_ZSTD = 2;
        constexpr uint32_t MODEL_ETC1S = 163, MODEL_UASTC = 166;
        constexpr uint32_t TRANSFER_SRGB = 2;
        // 표본의 채널 번호(채널 타입 바이트의 낮은 4 비트).
        constexpr uint32_t ETC1S_CHANNEL_AAA = 15;
        constexpr uint32_t UASTC_CHANNEL_RGBA = 3, UASTC_CHANNEL_RRRG = 5;
        /// 한도: 이보다 큰 크기·개수는 장치 한도에 앞서 CORRUPT 로 거릅니다(곱셈 넘침 막기).
        constexpr uint32_t MAX_DIMENSION = 1u << 16, MAX_LAYERS = 1u << 16, MAX_LEVELS = 17;

        uint32_t rd32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
        uint64_t rd64(const uint8_t* p) { uint64_t v; std::memcpy(&v, p, 8); return v; }
        uint16_t rd16(const uint8_t* p) { uint16_t v; std::memcpy(&v, p, 2); return v; }

        /// [offset, offset + length) 이 size 안인가(넘침 없이).
        bool inside(uint64_t offset, uint64_t length, uint64_t size) { return offset <= size && length <= size - offset; }

        /// RAW 의 vkFormat → 엔진 포맷. 없으면 NONE.
        TextureFormat fromVkFormat(uint32_t vk) {
            switch(vk) {
                case 9: return TextureFormat::R8_UNORM;
                case 16: return TextureFormat::RG8_UNORM;
                case 37: return TextureFormat::RGBA8_UNORM;
                case 43: return TextureFormat::RGBA8_SRGB;
                case 44: return TextureFormat::BGRA8_UNORM;
                case 50: return TextureFormat::BGRA8_SRGB;
                case 139: return TextureFormat::BC4_UNORM;
                case 145: return TextureFormat::BC7_UNORM;
                case 146: return TextureFormat::BC7_SRGB;
                case 151: return TextureFormat::ETC2_RGBA8_UNORM;
                case 152: return TextureFormat::ETC2_RGBA8_SRGB;
                case 153: return TextureFormat::EAC_R11_UNORM;
                case 157: return TextureFormat::ASTC_4X4_UNORM;
                case 158: return TextureFormat::ASTC_4X4_SRGB;
                default: return TextureFormat::NONE;
            }
        }

        bool isSrgbFormat(TextureFormat f) {
            return f == TextureFormat::RGBA8_SRGB || f == TextureFormat::BGRA8_SRGB || f == TextureFormat::BC7_SRGB
                || f == TextureFormat::ETC2_RGBA8_SRGB || f == TextureFormat::ASTC_4X4_SRGB;
        }

        /// 변환 대상의 UNORM 판(SRGB 면 UNORM 으로). 변환 대상이 아니면 NONE.
        TextureFormat transcodeBase(TextureFormat f) {
            switch(f) {
                case TextureFormat::ASTC_4X4_UNORM: case TextureFormat::ASTC_4X4_SRGB: return TextureFormat::ASTC_4X4_UNORM;
                case TextureFormat::BC7_UNORM: case TextureFormat::BC7_SRGB: return TextureFormat::BC7_UNORM;
                case TextureFormat::ETC2_RGBA8_UNORM: case TextureFormat::ETC2_RGBA8_SRGB: return TextureFormat::ETC2_RGBA8_UNORM;
                case TextureFormat::RGBA8_UNORM: case TextureFormat::RGBA8_SRGB: return TextureFormat::RGBA8_UNORM;
                default: return TextureFormat::NONE;
            }
        }

        TextureFormat srgbOf(TextureFormat base) {
            switch(base) {
                case TextureFormat::ASTC_4X4_UNORM: return TextureFormat::ASTC_4X4_SRGB;
                case TextureFormat::BC7_UNORM: return TextureFormat::BC7_SRGB;
                case TextureFormat::ETC2_RGBA8_UNORM: return TextureFormat::ETC2_RGBA8_SRGB;
                case TextureFormat::RGBA8_UNORM: return TextureFormat::RGBA8_SRGB;
                default: return base;
            }
        }

#if defined(YR_TEXTURE_TRANSCODE)
        basist::transcoder_texture_format basisTarget(TextureFormat base) {
            switch(base) {
                case TextureFormat::ASTC_4X4_UNORM: return basist::transcoder_texture_format::cTFASTC_LDR_4x4_RGBA;
                case TextureFormat::BC7_UNORM: return basist::transcoder_texture_format::cTFBC7_RGBA;
                case TextureFormat::ETC2_RGBA8_UNORM: return basist::transcoder_texture_format::cTFETC2_RGBA;
                default: return basist::transcoder_texture_format::cTFRGBA32;
            }
        }
#endif

        /// 밉 m 의 바이트 수(엔진 규칙: 블록 단위, 4 보다 작은 밉도 블록 하나).
        uint64_t imageBytes(TextureFormat f, uint32_t width, uint32_t height, uint32_t mip) {
            const uint32_t w = yr::max(1u, width >> mip), h = yr::max(1u, height >> mip);
            const uint32_t bw = formatBlockWidth(f), bh = formatBlockHeight(f);
            return uint64_t((w + bw - 1) / bw) * ((h + bh - 1) / bh) * formatBytes(f);
        }

#if defined(YR_TEXTURE_TRANSCODE)
        void initBasis() {
            static const bool done = (basist::basisu_transcoder_init(), true);   // 표 초기화는 한 번(정적 지역 변수의 초기화는 스레드 안전)
            (void)done;
        }
#endif
    }

    const uint8_t* Ktx2File::levelData(const Level& l) const {
        return l.source == 0 ? bytes_.data() + l.offset : unpacked_[l.source - 1].data();
    }

    Ktx2File::Result Ktx2File::open(Array<uint8_t>&& bytes, Ktx2File* out) {
        const uint8_t* d = bytes.data();
        const uint64_t size = bytes.size();
        if(size < 12 || std::memcmp(d, KTX2_ID, 12) != 0) { return size < 12 ? Result::TRUNCATED : Result::BAD_MAGIC; }
        if(size < HEADER_BYTES) { return Result::TRUNCATED; }
        const uint32_t vkFormat = rd32(d + 12), width = rd32(d + 20), height = rd32(d + 24), depth = rd32(d + 28);
        const uint32_t layerCount = rd32(d + 32), faceCount = rd32(d + 36), levelCount = rd32(d + 40), scheme = rd32(d + 44);
        const uint32_t dfdOffset = rd32(d + 48), dfdLength = rd32(d + 52);
        const uint64_t sgdOffset = rd64(d + 64), sgdLength = rd64(d + 72);
        const uint32_t levels = yr::max(1u, levelCount);
        if(width == 0 || width > MAX_DIMENSION || height > MAX_DIMENSION || layerCount > MAX_LAYERS || levels > MAX_LEVELS
            || (faceCount != 1 && faceCount != 6)) {
            return Result::CORRUPT;
        }
        if(height == 0 || depth != 0) { return Result::UNSUPPORTED; }   // 1D·3D
        if(faceCount == 6 && (layerCount != 0 || width != height)) { return faceCount == 6 && layerCount != 0 ? Result::UNSUPPORTED : Result::CORRUPT; }
        uint32_t maxMips = 1;
        for(uint32_t m = yr::max(width, height); m > 1; m >>= 1) { ++maxMips; }
        if(levels > maxMips) { return Result::CORRUPT; }
        if(!inside(HEADER_BYTES, uint64_t(levels) * 24, size)) { return Result::TRUNCATED; }

        // DFD: 기본 기술 블록 하나를 봅니다.
        if(dfdLength < 4 + 24 || !inside(dfdOffset, dfdLength, size)) { return Result::CORRUPT; }
        const uint8_t* dfd = d + dfdOffset;
        const uint32_t dfdTotal = rd32(dfd);
        const uint32_t blockSize = rd32(dfd + 4 + 4) >> 16;
        if(dfdTotal != dfdLength || blockSize < 24 || 4 + uint64_t(blockSize) > dfdLength || (rd32(dfd + 4) & 0x1FFFFu) != 0) {
            return Result::CORRUPT;   // 벤더 0(Khronos)·기술 타입 0(기본) 이어야 함
        }
        const uint8_t* basic = dfd + 4;
        const uint32_t model = basic[8], transfer = basic[10];
        const uint32_t samples = (blockSize - 24) / 16;

        Ktx2File f;
        f.width_ = width;
        f.height_ = height;
        f.faces_ = faceCount;
        f.fileLayers_ = layerCount;
        f.layers_ = yr::max(1u, layerCount);
        f.levels_ = levels;
        f.type_ = faceCount == 6 ? TextureType::CUBE : layerCount != 0 ? TextureType::TEXTURE_2D_ARRAY : TextureType::TEXTURE_2D;
        f.srgb_ = transfer == TRANSFER_SRGB;
        if(vkFormat != 0) {
            f.content_ = Content::RAW;
            f.rawFormat_ = fromVkFormat(vkFormat);
            if(f.rawFormat_ == TextureFormat::NONE || (scheme != SS_NONE && scheme != SS_ZSTD)) { return Result::UNSUPPORTED; }
            if(isCompressedFormat(f.rawFormat_) && (width % 4 != 0 || height % 4 != 0)) { return Result::UNSUPPORTED; }
            f.srgb_ = isSrgbFormat(f.rawFormat_);
        }
        else if(model == MODEL_ETC1S) {
            if(scheme != SS_BASISLZ || samples < 1 || samples > 2) { return Result::CORRUPT; }
            f.content_ = Content::ETC1S;
            f.alpha_ = samples == 2 && (basic[24 + 16 + 3] & 0x0Fu) == ETC1S_CHANNEL_AAA;
        }
        else if(model == MODEL_UASTC) {
            if((scheme != SS_NONE && scheme != SS_ZSTD) || samples != 1) { return scheme == SS_BASISLZ || samples != 1 ? Result::CORRUPT : Result::UNSUPPORTED; }
            f.content_ = Content::UASTC;
            const uint32_t channel = basic[24 + 3] & 0x0Fu;
            f.alpha_ = channel == UASTC_CHANNEL_RGBA || channel == UASTC_CHANNEL_RRRG;
        }
        else {
            return Result::UNSUPPORTED;   // UASTC HDR 등 다른 색 모델
        }
#if !defined(YR_TEXTURE_TRANSCODE)
        if(f.content_ != Content::RAW) {
            LOGWITH("Ktx2File::open: ETC1S/UASTC texture, but this build has no texture transcoder (YERM_TEXTURE_TRANSCODE=OFF)");
            return Result::NOT_BUILT;
        }
#endif

        // 레벨 색인과 레벨 크기.
        const uint32_t images = f.layers_ * faceCount;
        f.levelTable_.resize(levels);
        for(uint32_t m = 0; m < levels; ++m) {
            const uint8_t* e = d + HEADER_BYTES + size_t(m) * 24;
            const uint64_t offset = rd64(e), length = rd64(e + 8), raw = rd64(e + 16);
            if(!inside(offset, length, size) || length == 0) { return Result::CORRUPT; }
            uint64_t expect = 0;
            if(f.content_ == Content::RAW) { expect = imageBytes(f.rawFormat_, width, height, m) * images; }
            else if(f.content_ == Content::UASTC) { expect = imageBytes(TextureFormat::BC7_UNORM, width, height, m) * images; }   // 4×4 블록 16 바이트
            if(f.content_ != Content::ETC1S && raw != expect) { return Result::CORRUPT; }
            Level& l = f.levelTable_[m];
            if(scheme == SS_ZSTD) {
                Array<uint8_t> u(static_cast<size_t>(raw));
                const size_t got = ZSTD_decompress(u.data(), u.size(), d + offset, static_cast<size_t>(length));
                if(ZSTD_isError(got) || got != u.size()) { return Result::DECOMPRESS; }
                f.unpacked_.pushBack(std::move(u));
                l.source = uint32_t(f.unpacked_.size());
                l.size = raw;
            }
            else {
                if(f.content_ != Content::ETC1S && length != raw) { return Result::CORRUPT; }
                l.offset = offset;
                l.size = length;
            }
        }

        // BasisLZ 전역 자료: 길이만 봅니다(조각 자리는 변환기가 검사).
        if(f.content_ == Content::ETC1S) {
            const uint64_t imageCount = uint64_t(images) * levels;
            if(sgdLength < 20 || !inside(sgdOffset, sgdLength, size)) { return Result::CORRUPT; }
            const uint8_t* g = d + sgdOffset;
            const uint64_t need = 20 + 20 * imageCount + uint64_t(rd32(g + 4)) + rd32(g + 8) + rd32(g + 12) + rd32(g + 16);
            if(rd16(g) == 0 || rd16(g + 2) == 0 || rd32(g + 4) == 0 || rd32(g + 8) == 0 || rd32(g + 12) == 0 || need > sgdLength) {
                return Result::CORRUPT;
            }
            for(uint64_t i = 0; i < imageCount; ++i) {
                const uint8_t* desc = g + 20 + 20 * i;
                if(rd32(desc + 8) == 0 || (f.alpha_ && rd32(desc + 16) == 0)) { return Result::CORRUPT; }
            }
            f.sgdOffset_ = sgdOffset;
            f.sgdLength_ = sgdLength;
        }
        f.bytes_ = std::move(bytes);
        *out = std::move(f);
        return Result::OK;
    }

    Ktx2File::Result Ktx2File::chooseFormat(const TextureFormat* formats, uint32_t count, TextureFormat* out) const {
        if(!isOpen()) { return Result::NO_FORMAT; }
        if(content_ == Content::RAW) {
            if(!Graphics::supportsFormat(rawFormat_, FormatUsage::SAMPLED)) { return Result::NO_FORMAT; }
            *out = rawFormat_;
            return Result::OK;
        }
        if(!formats) {
            formats = TEXTURE_DEFAULT_FORMATS;
            count = uint32_t(std::size(TEXTURE_DEFAULT_FORMATS));
        }
        for(uint32_t i = 0; i < count; ++i) {
            if(transcodeBase(formats[i]) == TextureFormat::NONE) { return Result::NO_FORMAT; }
        }
        const bool blocksFit = width_ % 4 == 0 && height_ % 4 == 0;
        for(uint32_t i = 0; i < count; ++i) {
            const TextureFormat base = transcodeBase(formats[i]);
            const TextureFormat f = srgb_ ? srgbOf(base) : base;
            if(isCompressedFormat(f) && !blocksFit) { continue; }
            if(!Graphics::supportsFormat(f, FormatUsage::SAMPLED)) { continue; }
            *out = f;
            return Result::OK;
        }
        return Result::NO_FORMAT;
    }

    Ktx2File::Result Ktx2File::transcode(TextureFormat target, Array<uint8_t>* out) const {
        if(!isOpen()) { return Result::NO_FORMAT; }
        const uint32_t images = layers_ * faces_;
        if(content_ == Content::RAW) {
            if(target != rawFormat_) { return Result::NO_FORMAT; }
            // 레벨마다 [층·면] → 층·면마다 [밉].
            uint64_t total = 0;
            for(uint32_t m = 0; m < levels_; ++m) { total += imageBytes(target, width_, height_, m) * images; }
            out->resize(static_cast<size_t>(total));
            size_t at = 0;
            for(uint32_t i = 0; i < images; ++i) {
                for(uint32_t m = 0; m < levels_; ++m) {
                    const uint64_t n = imageBytes(target, width_, height_, m);
                    std::memcpy(out->data() + at, levelData(levelTable_[m]) + n * i, static_cast<size_t>(n));
                    at += static_cast<size_t>(n);
                }
            }
            return Result::OK;
        }
#if !defined(YR_TEXTURE_TRANSCODE)
        return Result::NOT_BUILT;   // open 이 RAW 만 받으므로 오지 않음
#else
        const TextureFormat base = transcodeBase(target);
        if(base == TextureFormat::NONE || (isCompressedFormat(target) && (width_ % 4 != 0 || height_ % 4 != 0))) { return Result::NO_FORMAT; }
        initBasis();
        const basist::transcoder_texture_format bf = basisTarget(base);
        const bool rgba32 = base == TextureFormat::RGBA8_UNORM;

        basist::basisu_lowlevel_etc1s_transcoder etc1s;
        basist::basisu_lowlevel_uastc_ldr_4x4_transcoder uastc;
        const uint8_t* g = bytes_.data() + sgdOffset_;
        if(content_ == Content::ETC1S) {
            const uint64_t imageCount = uint64_t(images) * levels_;
            const uint8_t* endpoints = g + 20 + 20 * imageCount;
            const uint32_t endpointBytes = rd32(g + 4), selectorBytes = rd32(g + 8), tableBytes = rd32(g + 12);
            if(!etc1s.decode_tables(endpoints + endpointBytes + selectorBytes, tableBytes)
                || !etc1s.decode_palettes(rd16(g), endpoints, endpointBytes, rd16(g + 2), endpoints + endpointBytes, selectorBytes)) {
                return Result::TRANSCODE_FAILED;
            }
        }

        uint64_t total = 0;
        for(uint32_t m = 0; m < levels_; ++m) { total += imageBytes(target, width_, height_, m) * images; }
        Array<uint8_t> pixels(static_cast<size_t>(total));
        size_t at = 0;
        for(uint32_t i = 0; i < images; ++i) {
            const uint32_t layer = i / faces_, face = i % faces_;
            for(uint32_t m = 0; m < levels_; ++m) {
                const uint32_t w = yr::max(1u, width_ >> m), h = yr::max(1u, height_ >> m);
                const uint32_t bx = (w + 3) / 4, by = (h + 3) / 4;
                const uint64_t n = imageBytes(target, width_, height_, m);
                const uint32_t capacity = rgba32 ? w * h : bx * by;   // 블록 또는 픽셀 수
                const Level& l = levelTable_[m];
                bool ok = false;
                if(content_ == Content::ETC1S) {
                    const uint64_t index = (uint64_t(m) * layers_ + layer) * faces_ + face;
                    const uint8_t* desc = g + 20 + 20 * index;
                    const uint64_t rgbOffset = l.offset + rd32(desc + 4), alphaLength = rd32(desc + 16);
                    ok = etc1s.transcode_image(bf, pixels.data() + at, capacity, bytes_.data(), uint32_t(bytes_.size()), bx, by, w, h, m,
                        rgbOffset, rd32(desc + 8), alphaLength ? l.offset + rd32(desc + 12) : 0, uint32_t(alphaLength), 0, alpha_, false);
                }
                else {
                    const uint64_t slice = uint64_t(bx) * by * 16;
                    ok = uastc.transcode_image(bf, pixels.data() + at, capacity, levelData(l) + slice * i, uint32_t(slice), bx, by, w, h, m,
                        0, uint32_t(slice), 0, alpha_, false);
                }
                if(!ok) { return Result::TRANSCODE_FAILED; }
                at += static_cast<size_t>(n);
            }
        }
        *out = std::move(pixels);
        return Result::OK;
#endif
    }

    Ktx2File::Result Ktx2File::createTexture(Texture* out, const TextureFormat* formats, uint32_t count) const {
        TextureFormat f = TextureFormat::NONE;
        Result r = chooseFormat(formats, count, &f);
        if(r != Result::OK) { return r; }
        Array<uint8_t> data;
        r = transcode(f, &data);
        if(r != Result::OK) { return r; }
        TextureCreationOptions o;
        o.type = type_;
        o.format = f;
        o.width = width_;
        o.height = height_;
        o.mipLevels = levels_;
        o.arrayLayers = type_ == TextureType::TEXTURE_2D_ARRAY ? layers_ : 1;
        o.data = data.data();
        Texture t = Graphics::createTexture(o);
        if(!t) {
            LOGWITH("Ktx2File::createTexture: createTexture failed, result", uint32_t(Graphics::lastResult()), "reason", uint32_t(Graphics::lastReason()));
            return Result::GRAPHICS;
        }
        *out = std::move(t);
        return Result::OK;
    }
}
