#ifndef YR_AUDIO_H_
#define YR_AUDIO_H_

// 오디오. miniaudio 노드 그래프를 우리가 직접 돌립니다(엔진은 쓰지 않음).
//
//   음성(voice) ─┐
//   음성(voice) ─┼─▶ 서브믹스[i] ─┐
//                │                 ├─▶ 그래프 끝점 ─▶ 장치(마스터 볼륨)
//   음성(voice) ─┴─▶ 서브믹스[j] ─┘
//
// 빌드 옵션 YERM_AUDIO(코드 정의 YR_AUDIO, 기본 ON)를 끄면 이 모듈을 짓지 않아 여기 것을 부르는 코드는 링크되지 않습니다.
// 서브믹스 수는 시작 때 AudioConfig 로 정해지고 바뀌지 않습니다.
// 노드는 내부 구현에만 보이고, 응용단에는 볼륨과 음성 핸들(Voice)만 엽니다.
// 모든 함수는 메인 스레드에서 부릅니다(Sound 를 만드는 decode·load 와 PcmStream 은 예외: 아래). 장치를 못 열면 로그만 남기고 무음으로 돕니다
// (play·openPcmStream 은 빈 핸들).

#include <cstddef>
#include <cstdint>
#include "../core/yr_interpolation.h"
#include "../core/yr_pack_format.h"
#include "../core/yr_shared_ptr.h"
#include "../core/yr_unique.h"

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
        /// 재생 비율(speed)이 r 이면 버퍼가 버티는 시간은 이것의 1/r 입니다.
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
        // SoundData 가 여기서 불완전하므로 생성·복사·해제는 cpp 에서 정의합니다(기본 생성도 해제를 끌어들임: 애셋 로더가 만듦).
        Sound();
        Sound(const Sound&);
        Sound(Sound&&) noexcept;
        Sound& operator=(const Sound&);
        Sound& operator=(Sound&&) noexcept;
        ~Sound();
        /// asset 의 ogg vorbis 를 storage 꼴로 들고 있습니다(PCM·ADPCM 은 통째로 디코드, STREAM 은 머리만 확인).
        /// 실패하거나 오디오가 없으면 빈 Sound.
        static Sound load(const char* assetPath, SoundStorage storage = SoundStorage::PCM);
        /// 붙인 팩의 (type, path) 로 같은 일을 합니다(readAsset(type, path)·AssetStream::open(type, path)).
        /// STREAM 은 압축 안 함 영역에 있어야 합니다(아니면 빈 Sound, lastAssetReason() 이 COMPRESSED_REGION).
        static Sound load(AssetType type, const char* path, SoundStorage storage = SoundStorage::PCM);
        /// ogg vorbis 바이트를 PCM 또는 ADPCM 으로 디코드합니다(data 는 부른 뒤 놓아도 됨). STREAM 이나 실패면 빈 Sound.
        /// load 와 이것은 작업 스레드에서 불러도 됩니다. 다만 Audio 가 init 된 뒤·free 전이어야 합니다(그래프 레이트로 바꿈).
        static Sound decode(const void* data, size_t size, SoundStorage storage = SoundStorage::PCM);
        explicit operator bool() const { return static_cast<bool>(data); }
        /// 그래프 샘플레이트 기준 프레임 수. STREAM 은 파일의 마지막 페이지에서 읽은 값으로 추정하며, 모르면 0.
        uint64_t frameCount() const;
    private:
        SharedPtr<detail::SoundData> data;
    };

    /// Audio::play 의 선택. 서브믹스만 반드시 정합니다(정수 하나면 암시적으로 바뀜: play(sound, 0)).
    struct PlayOptions {
        /// repeat 에 넣으면 끝없이 반복합니다.
        static constexpr uint32_t FOREVER = ~0u;

        PlayOptions(uint32_t submix, uint32_t repeat = 0, bool fireAndForget = false,
            float speed = 1.0f, Interpolation interpolation = Interpolation::LINEAR)
            : submix(submix), repeat(repeat), fireAndForget(fireAndForget), speed(speed), interpolation(interpolation) {}

        /// 붙일 서브믹스. Audio::MASTER 면 서브믹스를 거치지 않고 마스터에 바로 붙습니다.
        uint32_t submix;
        /// 처음 한 번 뒤에 더 도는 횟수. 0 이면 한 번만, FOREVER 면 끝없이. 재생 중에는 바꾸지 않습니다.
        uint32_t repeat;
        /// 빈 핸들을 돌려주고 끝까지 재생한 뒤 내부에서 회수합니다.
        bool fireAndForget;
        /// 재생 비율(샘플링 배율). 1 이 원래 빠르기, 2 면 두 배 빠르고 한 옥타브 높음. 0 이하·NaN 이면 재생하지 않습니다.
        /// 65536 을 넘으면 65536 으로 봅니다. Voice::setSpeed 로 재생 중에도 바꿀 수 있습니다.
        float speed;
        /// 비율이 1 이 아닐 때 원본 프레임 사이를 메우는 식(yr_interpolation.h, 셋 다 받음).
        /// 위치가 원본 프레임에 딱 맞으면 원본 그대로이고, 빠르게(비율 > 1) 재생할 때 앨리어싱을 거르지는 않습니다.
        Interpolation interpolation;
    };

    /// 재생 하나의 핸들. 이동만 되고, 놓으면(소멸·reset) 재생을 멈춥니다. 끝까지 둘 재생은 PlayOptions::fireAndForget 으로.
    /// 재생이 끝나도 핸들은 남고(isPlaying 이 false) 놓을 때 정리됩니다. Audio 가 내려간 뒤에는 아무것도 하지 않습니다.
    class Voice : public Unique<Voice, void*> {
        friend Unique;
        friend class Audio;
    public:
        static constexpr void* NONE = nullptr;
        Voice() = default;

        /// 재생을 끝냅니다. 핸들은 남습니다.
        void stop();
        /// 끝나거나(반복 포함) 멈추지 않았으면 true. 일시정지·virtual 중에도 true.
        bool isPlaying() const;

        /// 일시정지 동안은 시간도 멈춥니다(virtual 이어도).
        void pause();
        void resume();
        bool isPaused() const;

        /// 이 음성의 선형 배율. 1 이 원음. 서브믹스·마스터 볼륨과 곱해집니다.
        void setVolume(float volume);
        float volume() const;

        /// 재생 비율과 보간 식을 바꿉니다(PlayOptions::speed·interpolation 과 같음). 0 이하·NaN 비율이면 아무것도 하지 않습니다.
        /// 다음 오디오 처리 단위부터 반영되며, 일시정지·virtual 중에도 됩니다(virtual 은 흐르는 시간도 비율을 따름).
        void setSpeed(float speed, Interpolation interpolation);

        /// 켜면 소리를 내지도 풀지도 않고 시간만 흐릅니다. 끄면 흐른 시간만큼 뒤에서 이어 갑니다(들리기로는 음소거와 같음).
        /// STREAM 은 끌 때 파일을 그만큼 건너뜁니다(멀면 ogg 페이지 단위로 넘긴 뒤 맞춤).
        void setVirtual(bool on);
        bool isVirtual() const;
    private:
        using Unique::get;
        explicit Voice(void* node) : Unique(node) {}
        void disposeValue();
    };

    /// PcmStream 에 쓰는 샘플 꼴(채널 인터리브).
    enum class PcmFormat {
        S16,   ///< 부호 있는 16비트 정수
        F32,   ///< 32비트 실수, [-1, 1]
    };

    /// Audio::openPcmStream 의 선택. 레이트·채널·꼴은 써 넣을 원본의 것이고, 엔진이 그래프 레이트 스테레오 f32 로 바꿉니다.
    struct PcmStreamOptions {
        PcmStreamOptions(uint32_t submix, uint32_t sampleRate, uint32_t channels, PcmFormat format)
            : submix(submix), sampleRate(sampleRate), channels(channels), format(format) {}

        /// 붙일 서브믹스(Audio::MASTER 면 마스터에 바로).
        uint32_t submix;
        /// 원본 샘플레이트(1 이상).
        uint32_t sampleRate;
        /// 원본 채널 수(1 이상). 모노는 양쪽에, 3 채널 이상은 miniaudio 의 기본 채널 배치로 스테레오로 내립니다.
        uint32_t channels;
        PcmFormat format;
        /// 링 버퍼 길이(초, 그래프 레이트 기준). 0 이하면 AudioConfig::streamBufferSeconds.
        /// 막는 쓰기는 이만큼 앞서 채운 뒤 장치가 비우는 속도로 따라갑니다(소리가 늦게 들리는 정도이기도 함).
        float bufferSeconds = 0.0f;
    };

    /// 응용단이 PCM 을 밀어 넣는 재생 하나(동영상 소리, 합성음 등). 이동만 되고, 놓으면 멈추고 정리됩니다.
    ///
    /// 스레드: write·flush 는 한 스레드(채우는 쪽)에서만 부릅니다. pause·resume·setVolume·읽는 함수는 아무 스레드에서나 됩니다.
    /// 열기(Audio::openPcmStream)와 놓기도 아무 스레드에서나 되지만, 놓을 때는 다른 스레드가 write 중이면 안 됩니다.
    /// Audio 가 내려간 뒤(앱 끝)에는 아무것도 하지 않으므로 그 전에 놓으세요.
    /// 채운 게 모자라면 모자란 만큼 무음이 나고 재생 위치는 멈춥니다(끊김). 열자마자 재생 중이며, 채울 때까지는 무음입니다.
    class PcmStream : public Unique<PcmStream, void*> {
        friend Unique;
        friend class Audio;
    public:
        static constexpr void* NONE = nullptr;
        PcmStream() = default;

        /// 원본 frames 프레임을 써 넣고 받아들인 프레임 수를 돌려줍니다. 링이 차 있으면 자리가 날 때까지 최대 timeoutMs 기다립니다
        /// (0 이면 기다리지 않음 — 들어간 만큼만). 그래서 timeoutMs 를 넉넉히 주면 장치가 비우는 속도로 막혀 제 빠르기가 됩니다.
        /// 기다리는 동안은 1ms 씩 잡니다. 스레드가 없는 웹 빌드에서는 0 만 쓰세요(메인 스레드가 막힘).
        uint32_t write(const void* data, uint32_t frames, uint32_t timeoutMs);
        /// 아직 소리 나지 않은 것을 버리고(찾기·건너뛰기 때) 재생 위치를 0 으로 되돌립니다. write 와 같은 스레드에서.
        void flush();

        /// 일시정지 동안은 링에서 읽지 않습니다(채운 것은 남음).
        void pause();
        void resume();
        bool isPaused() const;

        /// 선형 배율. 1 이 원음. 서브믹스·마스터 볼륨과 곱해집니다.
        void setVolume(float volume);
        float volume() const;

        /// 열거나 flush 한 뒤 장치 쪽으로 넘어간 프레임 수(원본 레이트로 환산, 변환기 지연은 빼지 않음).
        uint64_t position() const;
        /// 써 넣었으나 아직 넘어가지 않은 양(그래프 레이트 프레임).
        uint64_t queuedFrames() const;
    private:
        using Unique::get;
        explicit PcmStream(void* node) : Unique(node) {}
        void disposeValue();
    };

    class Audio {
        friend class Context;
    public:
        /// PlayOptions::submix 에 넣으면 서브믹스를 거치지 않고 마스터(그래프 끝점)에 바로 붙습니다.
        static constexpr uint32_t MASTER = ~0u;

        /// 처음부터 재생합니다. 핸들을 놓으면 멈춥니다(fireAndForget 이면 빈 핸들).
        /// 범위 밖 서브믹스나 빈 Sound 면 빈 핸들.
        static Voice play(const Sound& sound, const PlayOptions& options);
        /// 응용단이 써 넣는 PCM 재생을 엽니다(PcmStream). 아무 스레드에서나 됩니다(앱 요청 E2).
        /// 오디오가 없거나, 범위 밖 서브믹스·레이트 0·채널 0·변환기를 못 만들면 빈 핸들.
        static PcmStream openPcmStream(const PcmStreamOptions& options);

        static uint32_t submixCount();
        /// 선형 배율. 1 이 원음.
        static void setSubmixVolume(uint32_t submix, float volume);
        static float submixVolume(uint32_t submix);
        static void setMasterVolume(float volume);
        static float masterVolume();
        /// 그래프 샘플레이트. 오디오가 없으면 0.
        static uint32_t sampleRate();
        /// android: 앱이 화면에서 완전히 사라진 동안(STOP ~ START)에도 장치를 돌릴지. 기본 false — 장치를 멈추고(배터리), 재생은 그 자리에서
        /// 멈췄다가 다시 보이면 이어집니다. 그동안 PcmStream::write 는 링이 차면 timeoutMs 까지 기다린 뒤 돌아옵니다.
        /// 다른 플랫폼은 최소화·탭 숨김에 장치를 멈추지 않으므로 아무 일도 하지 않습니다. 오디오가 없으면 무시합니다.
        static void setBackgroundPlayback(bool on);
    private:
        /// 장치와 그래프를 만듭니다. 장치는 첫 play·openPcmStream 때 돌기 시작합니다(웹은 지금 — 자동 재생 잠금 때문, 앱 요청 E32).
        /// 실패하면 아무것도 남기지 않고 false.
        static bool init(const AudioConfig& config);
        /// 끝난 음성을 그래프에서 떼고 음원을 놓은 뒤, 스트리밍 음성의 링 버퍼를 채웁니다. Context 가 프레임마다 부릅니다.
        /// 기본 출력 장치가 바뀌었으면 새 장치로 다시 엽니다(소리는 끊긴 자리에서 이어짐).
        /// android 는 앱이 사라지고 다시 보이는 데 맞춰 장치도 멈추고 돌립니다(setBackgroundPlayback).
        static void collect();
        /// 장치를 멈추고 전부 해제합니다. 두 번 불러도 됩니다.
        static void free();
    };

    namespace detail {
        /// 장치가 돌고 있는가(시험이 씀).
        bool audioDeviceRunning();
        /// 장치를 멈춰 두거나 풉니다. 풀 때는 소리를 낸 적이 있어야 다시 돕니다. android 는 Audio::collect 가 정하고, 그 밖에는 시험만 씁니다.
        void suspendAudioDevice(bool suspend);
        /// 기본 출력 장치가 바뀌었다고 표시하고 tick 을 깨웁니다(아무 스레드). 다음 Audio::collect 가 장치를 다시 엽니다. windows 는 엔진이
        /// 듣고 부르고, 그 밖에는 miniaudio·플랫폼이 스스로 따라가 시험만 부릅니다.
        void audioDeviceChanged();
    }
}

#endif // YR_AUDIO_H_
