#ifndef YR_OGG_STREAM_H_
#define YR_OGG_STREAM_H_

// ogg vorbis 를 asset 에서 조금씩 읽어 그래프 형식(스테레오 f32, 지정 레이트)으로 내보내는 디코더. 오디오 내부 전용입니다.
// 파일은 AssetStream 으로 읽고, stb_vorbis 의 pushdata API 로 풀고, miniaudio 데이터 변환기로 채널·레이트를 맞춥니다.
// 스레드는 가리지 않습니다. 한 객체는 한 스레드에서만 다룹니다.

#include <cstdint>
#include "../core/yr_unique_ptr.h"
#include "../core/yr_pack_format.h"

namespace yr::detail {

    class OggStream {
    public:
        struct Info {
            uint32_t channels = 0;
            uint32_t sampleRate = 0;
            /// 원본 레이트 기준 길이. 마지막 ogg 페이지의 granule 위치에서 읽으며, 못 찾으면 0.
            uint64_t frames = 0;
        };

        OggStream();
        ~OggStream();
        OggStream(const OggStream&) = delete;
        OggStream& operator=(const OggStream&) = delete;

        /// 파일을 열어 머리만 확인하고 닫습니다. 실패하면 false.
        /// packType 이 있으면 붙인 팩의 (*packType, assetPath) 를, 없으면 낱개 파일을 엽니다(open·restart 도 같음).
        static bool probe(const char* assetPath, Info* info, const AssetType* packType = nullptr);

        /// 재생용으로 엽니다. 출력은 스테레오 f32, outRate. 실패하면 false.
        bool open(const char* assetPath, uint32_t outRate, const AssetType* packType = nullptr);
        /// 같은 파일·레이트로 다시 열어 처음으로 되감습니다. 실패하면 false(이후 ended).
        bool restart();
        /// 최대 frames 프레임을 out(스테레오 인터리브)에 쓰고 쓴 수를 돌려줍니다. 끝에 닿으면 frames 보다 적습니다.
        uint64_t read(float* out, uint64_t frames);
        /// 출력 기준 frames 프레임을 내보내지 않고 건너뜁니다. 멀리 건너뛸 때는 ogg 페이지 머리만 읽고 넘긴 뒤
        /// 디코더를 다시 맞추고, 남은 만큼만 풀어서 버립니다. 끝을 넘으면 ended.
        void skip(uint64_t frames);
        /// open·restart 뒤로 내보내거나 건너뛴 출력 프레임 수.
        uint64_t position() const;
        bool ended() const;
    private:
        struct Impl;
        UniquePtr<Impl> impl;
    };
}

#endif // YR_OGG_STREAM_H_
