#ifndef YR_AUDIO_H_
#define YR_AUDIO_H_

// 오디오. miniaudio 노드 그래프를 우리가 직접 돌립니다(엔진은 쓰지 않음).
//
//   음성(voice) ─┐
//   음성(voice) ─┼─▶ 서브믹스[i] ─┐
//                │                 ├─▶ 그래프 끝점 ─▶ 장치(마스터 볼륨)
//   음성(voice) ─┴─▶ 서브믹스[j] ─┘
//
// 서브믹스 수는 시작 때 AudioConfig 로 정해지고 바뀌지 않습니다.
// 노드는 내부 구현에만 보이고, 응용단에는 볼륨만 엽니다.
// 모든 함수는 메인 스레드에서 부릅니다. 장치를 못 열면 로그만 남기고 무음으로 돕니다(play 는 아무 일도 안 함).

#include <cstdint>
#include "../core/yr_shared_ptr.h"

namespace yr {

    class Context;

    namespace detail { struct SoundData; }

    /// 시작 때 정하는 오디오 설정.
    struct AudioConfig {
        uint32_t submixCount = 1;
        /// 그래프가 도는 샘플레이트. 장치가 다르면 miniaudio 가 장치 쪽에서 변환합니다.
        /// 음원은 불러올 때 이 레이트로 바꿔 둡니다.
        uint32_t sampleRate = 48000;
        /// 스트리밍 음성 하나의 링 버퍼 길이(초). 채우는 쪽이 이만큼 멈춰도 끊기지 않습니다.
        /// 지금은 메인 스레드가 프레임마다 채우므로 프레임이 이보다 오래 멈추면 그 사이가 무음이 됩니다.
        float streamBufferSeconds = 0.5f;
    };

    /// 음원을 어떤 꼴로 들고 있을지. 불러올 때 고릅니다.
    enum class SoundStorage {
        /// 그래프 레이트·스테레오 f32. 재생 비용이 가장 낮고 메모리는 가장 큼(초당 384KB @48kHz).
        PCM,
        /// 그래프 레이트 IMA ADPCM, 원본 채널(모노는 모노) 유지. 메모리는 PCM 의 1/8(모노면 1/16), 재생 중 블록 단위로 풂.
        ADPCM,
        /// 경로만 들고, 재생마다 asset 을 열어 조금씩 풉니다. 메모리는 음성마다 링 버퍼(streamBufferSeconds)뿐.
        /// 같은 Sound 를 동시에 여러 번 틀면 각자 따로 엽니다.
        STREAM,
    };

    /// 음원. 복사하면 같은 데이터를 함께 가리킵니다.
    /// 재생 중인 음성이 붙잡고 있으므로 재생 도중 놓아도 됩니다.
    class Sound {
        friend class Audio;
    public:
        Sound() = default;
        // SoundData 가 여기서 불완전하므로 복사·해제는 cpp 에서 정의합니다.
        Sound(const Sound&);
        Sound(Sound&&) noexcept;
        Sound& operator=(const Sound&);
        Sound& operator=(Sound&&) noexcept;
        ~Sound();
        /// asset 의 ogg vorbis 를 storage 꼴로 들고 있습니다(PCM·ADPCM 은 통째로 디코드, STREAM 은 머리만 확인).
        /// 실패하거나 오디오가 없으면 빈 Sound.
        static Sound load(const char* assetPath, SoundStorage storage = SoundStorage::PCM);
        explicit operator bool() const { return static_cast<bool>(data); }
        /// 그래프 샘플레이트 기준 프레임 수. STREAM 은 파일의 마지막 페이지에서 읽은 값으로 추정하며, 모르면 0.
        uint64_t frameCount() const;
    private:
        SharedPtr<detail::SoundData> data;
    };

    class Audio {
        friend class Context;
    public:
        /// 처음부터 끝까지 한 번 재생합니다. 끝나면 내부에서 회수합니다. 범위 밖 서브믹스나 빈 Sound 는 무시.
        static void play(const Sound& sound, uint32_t submix);

        static uint32_t submixCount();
        /// 선형 배율. 1 이 원음.
        static void setSubmixVolume(uint32_t submix, float volume);
        static float submixVolume(uint32_t submix);
        static void setMasterVolume(float volume);
        static float masterVolume();
        /// 그래프 샘플레이트. 오디오가 없으면 0.
        static uint32_t sampleRate();
    private:
        /// 장치와 그래프를 만들고 재생을 시작합니다. 실패하면 아무것도 남기지 않고 false.
        static bool init(const AudioConfig& config);
        /// 끝난 음성을 그래프에서 떼고 음원을 놓은 뒤, 스트리밍 음성의 링 버퍼를 채웁니다. Context 가 프레임마다 부릅니다.
        static void collect();
        /// 장치를 멈추고 전부 해제합니다. 두 번 불러도 됩니다.
        static void free();
    };
}

#endif // YR_AUDIO_H_
