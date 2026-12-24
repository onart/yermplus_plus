#ifndef YR_KTX2_H_
#define YR_KTX2_H_

// KTX2 텍스처 읽기(spec-07a K5). 껍데기(머리·레벨 색인·DFD·초압축 방식)를 직접 읽고, 내용은 셋 중 하나입니다.
//   RAW    vkFormat 이 엔진 포맷(TextureFormat)에 대응하는 것. 그대로 올립니다(초압축 없음 또는 zstd).
//   ETC1S  BasisLZ 초압축(vkFormat 0, DFD 색 모델 ETC1S). basisu 변환기로 대상 포맷으로 바꿉니다.
//   UASTC  UASTC LDR 4×4(vkFormat 0, DFD 색 모델 UASTC, 초압축 없음 또는 zstd). basisu 변환기로 바꿉니다.
// 범위: 2D·2D 배열·큐브, 밉, LDR. 3D·큐브 배열·HDR(UASTC HDR·BC6H·float 포맷)·zlib 초압축은 UNSUPPORTED 입니다.
// 빌드 옵션 YERM_TEXTURE_TRANSCODE(코드 정의 YR_TEXTURE_TRANSCODE, 기본 ON)를 끄면 basisu 가 빠지고 RAW 만 읽습니다(ETC1S·UASTC 는 open 이 NOT_BUILT).
// 키·값 메타데이터는 읽지 않습니다. 레벨 수 0(런타임 밉 생성 요청)은 밉 1 로 봅니다.
//
//   Ktx2File f;
//   if (Ktx2File::open(std::move(bytes), &f) == Ktx2File::Result::OK) {   // 아무 스레드: 검사 + zstd 풀기
//       Texture t;
//       f.createTexture(&t);                                              // tick 스레드: 포맷 고르기 + 변환 + 생성
//   }
//
// 대상 포맷(ETC1S·UASTC): 목록(기본 TEXTURE_DEFAULT_FORMATS)에서 장치가 샘플링하는 첫 포맷. 파일의 DFD 전달 함수가 sRGB 면 그 포맷의
// SRGB 판을 씁니다. 블록 압축 포맷은 밉 0 의 너비·높이가 4 의 배수일 때만 고릅니다(Graphics::createTexture 의 규칙). RGBA8 은 늘 됩니다.
//
// 데이터 순서는 KTX2(레벨마다 층·면)와 엔진(층·면마다 밉 0, 1, …)이 달라 transcode 가 엔진 순서로 다시 놓습니다.

#include <cstddef>
#include <cstdint>
#include "yr_array.h"

#include "yr_gfx_resource.h"

namespace yr {

    /// ETC1S·UASTC 의 변환 대상 기본 순서(UNORM 으로 적고 sRGB 파일은 SRGB 판을 씀). 품질·크기 순: ASTC 4×4(모바일) → BC7(PC) →
    /// ETC2 RGBA(GLES 3 기본) → RGBA8(늘 됨).
    constexpr TextureFormat TEXTURE_DEFAULT_FORMATS[] = {
        TextureFormat::ASTC_4X4_UNORM, TextureFormat::BC7_UNORM, TextureFormat::ETC2_RGBA8_UNORM, TextureFormat::RGBA8_UNORM };

    class Ktx2File {
    public:
        enum class Result {
            OK,
            /// 머리·색인이 파일보다 김.
            TRUNCATED,
            /// KTX2 식별자가 아님.
            BAD_MAGIC,
            /// 색인·DFD·레벨·전역 자료가 맞지 않음(자리가 파일 밖, 크기가 내용과 다름 등).
            CORRUPT,
            /// 범위 밖(3D·큐브 배열·HDR·zlib·엔진에 없는 vkFormat·DFD 색 모델).
            UNSUPPORTED,
            /// zstd 로 푼 레벨이 깨짐.
            DECOMPRESS,
            /// 목록의 어느 포맷도 이 장치가 샘플링하지 못함(RAW 면 그 포맷을 샘플링하지 못함), 또는 목록에 변환 대상이 아닌 포맷.
            NO_FORMAT,
            /// basisu 변환 실패.
            TRANSCODE_FAILED,
            /// 텍스처 생성 실패. Graphics::lastResult()·lastReason() 을 보십시오.
            GRAPHICS,
            /// 내용이 ETC1S·UASTC 인데 이 빌드에 텍스처 압축 변환 모듈이 없음(빌드 옵션 YERM_TEXTURE_TRANSCODE).
            NOT_BUILT,
        };
        enum class Content { RAW, ETC1S, UASTC };

        Ktx2File() = default;
        Ktx2File(Ktx2File&&) noexcept = default;
        Ktx2File& operator=(Ktx2File&&) noexcept = default;
        Ktx2File(const Ktx2File&) = delete;
        Ktx2File& operator=(const Ktx2File&) = delete;

        /// 바이트를 맡아 검사하고 zstd 레벨을 풉니다. 아무 스레드에서나 됩니다. 실패하면 out 은 건드리지 않습니다.
        static Result open(Array<uint8_t>&& bytes, Ktx2File* out);

        bool isOpen() const noexcept { return width_ != 0; }
        Content content() const noexcept { return content_; }
        TextureType type() const noexcept { return type_; }
        uint32_t width() const noexcept { return width_; }
        uint32_t height() const noexcept { return height_; }
        /// 배열의 층 수(배열이 아니면 1). 큐브의 면은 세지 않습니다.
        uint32_t arrayLayers() const noexcept { return layers_; }
        uint32_t mipLevels() const noexcept { return levels_; }
        /// DFD 전달 함수가 sRGB.
        bool isSrgb() const noexcept { return srgb_; }
        /// ETC1S·UASTC 가 알파를 담음(RAW 는 포맷이 말함).
        bool hasAlpha() const noexcept { return alpha_; }
        /// RAW 의 포맷(ETC1S·UASTC 면 NONE).
        TextureFormat rawFormat() const noexcept { return rawFormat_; }

        /// 변환 대상을 고릅니다(위 규칙). tick 스레드(Graphics::supportsFormat). formats 가 nullptr 이면 기본 목록.
        Result chooseFormat(const TextureFormat* formats, uint32_t count, TextureFormat* out) const;
        /// target 으로 바꾼 텍셀을 엔진 순서(층·면마다 밉 0, 1, …)로 냅니다. 아무 스레드에서나 됩니다.
        /// RAW 는 target 이 rawFormat 이어야 하고, ETC1S·UASTC 는 ASTC 4×4·BC7·ETC2 RGBA·RGBA8(UNORM·SRGB)만 됩니다(아니면 NO_FORMAT).
        Result transcode(TextureFormat target, Array<uint8_t>* out) const;
        /// chooseFormat + transcode + Graphics::createTexture. tick 스레드. 실패하면 out 은 건드리지 않습니다.
        Result createTexture(Texture* out, const TextureFormat* formats = nullptr, uint32_t count = 0) const;

    private:
        struct Level {
            /// 0 이면 bytes_ 안, 아니면 unpacked_[source - 1] 안.
            uint32_t source = 0;
            uint64_t offset = 0;
            uint64_t size = 0;
        };
        const uint8_t* levelData(const Level& l) const;

        Array<uint8_t> bytes_;
        Array<Array<uint8_t>> unpacked_;
        Array<Level> levelTable_;
        Content content_ = Content::RAW;
        TextureType type_ = TextureType::TEXTURE_2D;
        TextureFormat rawFormat_ = TextureFormat::NONE;
        uint32_t width_ = 0, height_ = 0, layers_ = 1, faces_ = 1, levels_ = 1;
        /// KTX2 의 layerCount 그대로(0 = 배열 아님). ETC1S 영상 표의 순서에 씁니다.
        uint32_t fileLayers_ = 0;
        bool srgb_ = false, alpha_ = false;
        /// ETC1S 전역 자료(SGD)의 자리.
        uint64_t sgdOffset_ = 0, sgdLength_ = 0;
    };
}

#endif // YR_KTX2_H_
