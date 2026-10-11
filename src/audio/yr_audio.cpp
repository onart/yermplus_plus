#include "yr_audio.h"
#include "yr_adpcm.h"
#include "../core/yr_log.h"
#include "../platform/yr_file.h"

#include <miniaudio/miniaudio.h>
#define STB_VORBIS_HEADER_ONLY
#include <stb/stb_vorbis.c>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <vector>

namespace yr {

    namespace detail {
        /// 그래프 샘플레이트로 바꿔 둔 음원. storage 에 따라 둘 중 하나만 찹니다.
        struct SoundData {
            SoundStorage storage = SoundStorage::PCM;
            uint64_t frameCount = 0;
            std::vector<float> pcm;       // PCM: 스테레오 f32 인터리브
            std::vector<uint8_t> adpcm;   // ADPCM: yr_adpcm.h 의 블록들
            uint32_t adpcmChannels = 0;   // ADPCM: 1 또는 2
        };
    }

    namespace {
        constexpr ma_uint32 CHANNELS = 2;

        // ---------------------------------------------------------------- 서브믹스 노드
        // 입력 1, 출력 1 인 통과 노드. 붙은 음성들은 miniaudio 가 입력 버스에서 미리 섞어 주고,
        // 볼륨은 출력 버스 볼륨으로 겁니다.
        struct Submix {
            ma_node_base base;   // 반드시 첫 멤버(ma_node API 가 이 주소로 다룸)
        };

        void submixProcess(ma_node*, const float**, ma_uint32*, float**, ma_uint32*) {}

        ma_node_vtable submixVtable = { submixProcess, nullptr, 1, 1, MA_NODE_FLAG_PASSTHROUGH };

        // ---------------------------------------------------------------- 음성 노드
        // 입력 0, 출력 1. 음원을 커서부터 내보내고, 끝나면 무음을 내며 done 을 세웁니다.
        // ADPCM 은 출력 버퍼에 바로 풉니다. 앞 샘플의 상태를 이어받아야 하므로 채널별 상태를 들고 다니며,
        // 블록 첫 프레임에서는 머리글에서 다시 읽습니다. 커서는 0 부터 앞으로만 갑니다(임의 위치로 옮기려면 블록 머리부터 풀어 와야 함).
        // sound·cursor 는 붙이기 전에 메인 스레드가 쓰고, 붙은 뒤에는 오디오 스레드만 씁니다.
        struct Voice {
            ma_node_base base;   // 반드시 첫 멤버
            const detail::SoundData* sound = nullptr;
            uint64_t cursor = 0;
            detail::AdpcmState adpcm[2];
            std::atomic<bool> done{ false };
            // 메인 스레드 전용
            SharedPtr<detail::SoundData> hold;
            bool initialized = false;
        };

        /// n 프레임을 out 에 씁니다. n 은 남은 프레임 이하.
        void readAdpcm(Voice* v, float* out, ma_uint32 n) {
            const detail::SoundData* s = v->sound;
            const size_t blockBytes = detail::adpcmBlockBytes(s->adpcmChannels);
            while (n > 0) {
                const uint64_t b = v->cursor / detail::ADPCM_BLOCK_FRAMES;
                const uint32_t offset = uint32_t(v->cursor % detail::ADPCM_BLOCK_FRAMES);
                const ma_uint32 k = std::min<ma_uint32>(n, detail::ADPCM_BLOCK_FRAMES - offset);
                detail::adpcmDecodeStereo(s->adpcm.data() + b * blockBytes, s->adpcmChannels, offset, k, v->adpcm, out);
                out += size_t(k) * CHANNELS;
                v->cursor += k;
                n -= k;
            }
        }

        void voiceProcess(ma_node* node, const float**, ma_uint32*, float** out, ma_uint32* outCount) {
            Voice* v = reinterpret_cast<Voice*>(node);
            const detail::SoundData* s = v->sound;
            const ma_uint32 cap = *outCount;
            const uint64_t left = s->frameCount - v->cursor;
            const ma_uint32 n = static_cast<ma_uint32>(std::min<uint64_t>(left, cap));
            if (s->storage == SoundStorage::ADPCM) {
                readAdpcm(v, out[0], n);
            }
            else {
                std::memcpy(out[0], s->pcm.data() + v->cursor * CHANNELS, size_t(n) * CHANNELS * sizeof(float));
                v->cursor += n;
            }
            if (n < cap) {
                std::memset(out[0] + size_t(n) * CHANNELS, 0, size_t(cap - n) * CHANNELS * sizeof(float));
                v->done.store(true, std::memory_order_release);
            }
        }

        ma_node_vtable voiceVtable = { voiceProcess, nullptr, 0, 1, 0 };

        // ---------------------------------------------------------------- 상태
        struct AudioState {
            ma_node_graph graph{};
            ma_device device{};
            bool graphInitialized = false;
            bool deviceInitialized = false;
            uint32_t sampleRate = 0;
            std::vector<std::unique_ptr<Submix>> submixes;   // 노드 주소가 움직이면 안 되므로 각각 할당
            std::vector<std::unique_ptr<Voice>> voices;
            std::vector<Voice*> busy;                         // 그래프에 붙어 있는 음성
            std::vector<Voice*> idle;                         // 다시 쓸 음성(초기화됐고 떨어져 있음)

            ~AudioState() {
                // 장치부터 멈춰 오디오 스레드가 그래프를 더 읽지 않게 한 뒤 노드를 내립니다.
                if (deviceInitialized) { ma_device_uninit(&device); }
                for (auto& v : voices) { if (v->initialized) { ma_node_uninit(&v->base, nullptr); } }
                for (auto& s : submixes) { ma_node_uninit(&s->base, nullptr); }
                if (graphInitialized) { ma_node_graph_uninit(&graph, nullptr); }
            }
        };

        AudioState* state = nullptr;

        void dataCallback(ma_device* device, void* output, const void*, ma_uint32 frameCount) {
            auto s = static_cast<AudioState*>(device->pUserData);
            ma_node_graph_read_pcm_frames(&s->graph, output, frameCount, nullptr);
        }

        Voice* acquireVoice() {
            if (!state->idle.empty()) {
                Voice* v = state->idle.back();
                state->idle.pop_back();
                return v;
            }
            auto v = std::make_unique<Voice>();
            ma_node_config cfg = ma_node_config_init();
            cfg.vtable = &voiceVtable;
            cfg.pOutputChannels = &CHANNELS;
            // 만들 때는 아무 데도 붙지 않습니다. ma_node_init 은 출력 버스를 끝점에 붙이지 않습니다.
            if (ma_node_init(&state->graph, &cfg, nullptr, &v->base) != MA_SUCCESS) {
                LOGWITH("Failed to create voice node");
                return nullptr;
            }
            v->initialized = true;
            state->voices.push_back(std::move(v));
            return state->voices.back().get();
        }
    }

    // ---------------------------------------------------------------- Sound
    Sound::Sound(const Sound&) = default;
    Sound::Sound(Sound&&) noexcept = default;
    Sound& Sound::operator=(const Sound&) = default;
    Sound& Sound::operator=(Sound&&) noexcept = default;
    Sound::~Sound() = default;

    Sound Sound::load(const char* assetPath, SoundStorage storage) {
        if (!state) { return {}; }
        std::vector<uint8_t> file = readAsset(assetPath);
        if (file.empty()) { return {}; }

        int err = 0;
        stb_vorbis* vorbis = stb_vorbis_open_memory(file.data(), static_cast<int>(file.size()), &err, nullptr);
        if (!vorbis) {
            LOGWITH("Failed to open ogg vorbis:", assetPath, "error", err);
            return {};
        }
        const stb_vorbis_info info = stb_vorbis_get_info(vorbis);
        const uint64_t srcFrames = stb_vorbis_stream_length_in_samples(vorbis);
        std::vector<float> src(size_t(srcFrames) * info.channels);
        uint64_t got = 0;
        while (got < srcFrames) {
            const int n = stb_vorbis_get_samples_float_interleaved(vorbis, info.channels,
                src.data() + got * info.channels, static_cast<int>((srcFrames - got) * info.channels));
            if (n <= 0) { break; }
            got += uint64_t(n);
        }
        stb_vorbis_close(vorbis);
        if (got == 0) {
            LOGWITH("Empty ogg vorbis:", assetPath);
            return {};
        }

        // 그래프 레이트로 한 번에 바꿉니다. PCM 은 스테레오로, ADPCM 은 모노면 모노 그대로(3채널 이상은 스테레오로 내림).
        const ma_uint32 channels = (storage == SoundStorage::ADPCM && info.channels == 1) ? 1 : CHANNELS;
        const ma_uint64 dstFrames = ma_convert_frames(nullptr, 0, ma_format_f32, channels, state->sampleRate,
            src.data(), got, ma_format_f32, ma_uint32(info.channels), ma_uint32(info.sample_rate));
        if (dstFrames == 0) {
            LOGWITH("Failed to convert sound:", assetPath);
            return {};
        }
        std::vector<float> pcm(size_t(dstFrames) * channels);
        const ma_uint64 frames = ma_convert_frames(pcm.data(), dstFrames, ma_format_f32, channels, state->sampleRate,
            src.data(), got, ma_format_f32, ma_uint32(info.channels), ma_uint32(info.sample_rate));

        auto data = makeShared<detail::SoundData>();
        data->storage = storage;
        data->frameCount = frames;
        if (storage == SoundStorage::ADPCM) {
            data->adpcm = detail::adpcmEncode(pcm.data(), frames, channels);
            data->adpcmChannels = channels;
        }
        else {
            data->pcm = std::move(pcm);
        }

        Sound s;
        s.data = std::move(data);
        return s;
    }

    uint64_t Sound::frameCount() const {
        return data ? data->frameCount : 0;
    }

    // ---------------------------------------------------------------- Audio
    bool Audio::init(const AudioConfig& config) {
        if (state) { return true; }
        auto owner = std::make_unique<AudioState>();
        AudioState* s = owner.get();
        s->sampleRate = config.sampleRate;

        ma_node_graph_config graphConfig = ma_node_graph_config_init(CHANNELS);
        if (ma_node_graph_init(&graphConfig, nullptr, &s->graph) != MA_SUCCESS) {
            LOGWITH("Failed to create audio node graph");
            return false;
        }
        s->graphInitialized = true;

        ma_node* endpoint = ma_node_graph_get_endpoint(&s->graph);
        for (uint32_t i = 0; i < config.submixCount; ++i) {
            auto m = std::make_unique<Submix>();
            ma_node_config cfg = ma_node_config_init();
            cfg.vtable = &submixVtable;
            cfg.pInputChannels = &CHANNELS;
            cfg.pOutputChannels = &CHANNELS;
            if (ma_node_init(&s->graph, &cfg, nullptr, &m->base) != MA_SUCCESS) {
                LOGWITH("Failed to create submix node", i);
                return false;
            }
            s->submixes.push_back(std::move(m));
            ma_node_attach_output_bus(&s->submixes.back()->base, 0, endpoint, 0);
        }

        ma_device_config deviceConfig = ma_device_config_init(ma_device_type_playback);
        deviceConfig.playback.format = ma_format_f32;
        deviceConfig.playback.channels = CHANNELS;
        deviceConfig.sampleRate = config.sampleRate;
        deviceConfig.dataCallback = dataCallback;
        deviceConfig.pUserData = s;
        if (ma_device_init(nullptr, &deviceConfig, &s->device) != MA_SUCCESS) {
            LOGWITH("Failed to open audio device");
            return false;
        }
        s->deviceInitialized = true;
        if (ma_device_start(&s->device) != MA_SUCCESS) {
            LOGWITH("Failed to start audio device");
            return false;
        }

        state = owner.release();
        return true;
    }

    void Audio::collect() {
        if (!state) { return; }
        auto& busy = state->busy;
        for (size_t i = 0; i < busy.size();) {
            Voice* v = busy[i];
            if (!v->done.load(std::memory_order_acquire)) { ++i; continue; }
            // 떼기는 오디오 스레드가 이 노드를 다 읽을 때까지 기다리므로, 이후 음원을 놓아도 안전합니다.
            ma_node_detach_output_bus(&v->base, 0);
            v->hold.reset();
            state->idle.push_back(v);
            busy[i] = busy.back();
            busy.pop_back();
        }
    }

    void Audio::free() {
        delete state;
        state = nullptr;
    }

    void Audio::play(const Sound& sound, uint32_t submix) {
        if (!state || !sound || submix >= state->submixes.size()) { return; }
        Voice* v = acquireVoice();
        if (!v) { return; }
        v->hold = sound.data;
        v->sound = v->hold.get();
        v->cursor = 0;   // 0 에서 시작하므로 ADPCM 상태는 첫 블록 머리글에서 읽힘
        v->done.store(false, std::memory_order_relaxed);
        // 붙이는 순간부터 오디오 스레드가 읽습니다. 위의 쓰기는 붙이기의 원자 연산이 내보냅니다.
        if (ma_node_attach_output_bus(&v->base, 0, &state->submixes[submix]->base, 0) != MA_SUCCESS) {
            LOGWITH("Failed to attach voice to submix", submix);
            v->hold.reset();
            state->idle.push_back(v);
            return;
        }
        state->busy.push_back(v);
    }

    uint32_t Audio::submixCount() {
        return state ? static_cast<uint32_t>(state->submixes.size()) : 0;
    }

    void Audio::setSubmixVolume(uint32_t submix, float volume) {
        if (!state || submix >= state->submixes.size()) { return; }
        ma_node_set_output_bus_volume(&state->submixes[submix]->base, 0, volume);
    }

    float Audio::submixVolume(uint32_t submix) {
        if (!state || submix >= state->submixes.size()) { return 0.0f; }
        return ma_node_get_output_bus_volume(&state->submixes[submix]->base, 0);
    }

    void Audio::setMasterVolume(float volume) {
        if (state) { ma_device_set_master_volume(&state->device, volume); }
    }

    float Audio::masterVolume() {
        float v = 0.0f;
        if (state) { ma_device_get_master_volume(&state->device, &v); }
        return v;
    }

    uint32_t Audio::sampleRate() {
        return state ? state->sampleRate : 0;
    }
}
