#ifndef YR_AUDIO_ASSET_H_
#define YR_AUDIO_ASSET_H_

// 소리(ogg vorbis)의 애셋 로더(spec-07a K4). 저장 꼴(SoundStorage)마다 타입이 다릅니다.
//
//   load<Sound>        PCM. 디코드·레이트 변환을 작업 스레드에서(Sound::decode).
//   load<AdpcmSound>   ADPCM. 같음.
//   load<StreamSound>  STREAM. 통째로 읽지 않고 머리만 확인해 팩 영역 위의 창을 듭니다. 재생마다 그 영역을 조금씩 읽습니다.
//                      압축 안 함 영역에 구워야 합니다(yr_pack 의 stream 표시). 압축 영역이면 READ + COMPRESSED_REGION.
//
// 같은 (타입, 경로)를 두 꼴로 동시에 들 수는 없습니다(나중 주문이 TYPE_MISMATCH). 쓰는 로더만 addLoader 합니다.
// Audio 가 init 된 뒤·free 전에 주문하십시오(그래프 레이트로 바꿈). 오디오가 없으면 DECODE(세부 값 0).

#include <cstdint>
#include <utility>
#include <vector>

#include "../core/yr_asset_manager.h"
#include "yr_audio.h"

namespace yr {

    /// ADPCM 꼴로 불러온 소리.
    struct AdpcmSound {
        Sound sound;
    };
    /// STREAM 꼴로 불러온 소리.
    struct StreamSound {
        Sound sound;
    };

    template<> struct AssetLoader<Sound> {
        static constexpr AssetType TYPE = AssetType::AUDIO;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = Sound;
        static bool dependencies(const std::vector<uint8_t>&, std::vector<AssetId>*, uint32_t*) { return true; }
        static bool decode(std::vector<uint8_t>&& bytes, Staged* out, uint32_t*) {
            *out = Sound::decode(bytes.data(), bytes.size(), SoundStorage::PCM);
            return static_cast<bool>(*out);
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, Sound* out, uint32_t*) {
            *out = std::move(staged);
            return true;
        }
    };

    template<> struct AssetLoader<AdpcmSound> {
        static constexpr AssetType TYPE = AssetType::AUDIO;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = Sound;
        static bool dependencies(const std::vector<uint8_t>&, std::vector<AssetId>*, uint32_t*) { return true; }
        static bool decode(std::vector<uint8_t>&& bytes, Staged* out, uint32_t*) {
            *out = Sound::decode(bytes.data(), bytes.size(), SoundStorage::ADPCM);
            return static_cast<bool>(*out);
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, AdpcmSound* out, uint32_t*) {
            out->sound = std::move(staged);
            return true;
        }
    };

    template<> struct AssetLoader<StreamSound> {
        static constexpr AssetType TYPE = AssetType::AUDIO;
        static constexpr bool HAS_DEPENDENCIES = false;
        static constexpr bool STREAMED = true;
        using Staged = Sound;
        static bool open(const AssetId& id, Staged* out, uint32_t*) {
            *out = Sound::load(id.type, id.path.c_str(), SoundStorage::STREAM);
            return static_cast<bool>(*out);
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, StreamSound* out, uint32_t*) {
            out->sound = std::move(staged);
            return true;
        }
    };
}

#endif // YR_AUDIO_ASSET_H_
