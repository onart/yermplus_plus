#include "yr_audio.h"
#include "yr_adpcm.h"
#include "yr_ogg_stream.h"
#include "../core/yr_log.h"
#include "../platform/yr_file.h"

#include <miniaudio/miniaudio.h>
#define STB_VORBIS_HEADER_ONLY
#include <stb/stb_vorbis.c>

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace yr {

    namespace detail {
        /// 음원. storage 에 따라 해당 칸만 찹니다. PCM·ADPCM 은 그래프 샘플레이트로 바꿔 둔 것입니다.
        struct SoundData {
            SoundStorage storage = SoundStorage::PCM;
            uint64_t frameCount = 0;
            std::vector<float> pcm;       // PCM: 스테레오 f32 인터리브
            std::vector<uint8_t> adpcm;   // ADPCM: yr_adpcm.h 의 블록들
            uint32_t adpcmChannels = 0;   // ADPCM: 1 또는 2
            std::string path;             // STREAM: 재생마다 여는 asset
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

        // ---------------------------------------------------------------- 스트리밍 링 버퍼
        // 단일 생산자(채우는 쪽, 지금은 메인 스레드)·단일 소비자(오디오 스레드). 위치는 계속 늘어나는 프레임 수이고
        // 칸은 위치 % capacity. 채우는 쪽은 written 을, 읽는 쪽은 readPos 를 release 로 내놓습니다.
        // 원본이 끝나면 채우는 쪽이 마지막 written 을 내놓은 뒤 eof 를 세웁니다.
        // 채우는 함수(fillStream)는 스레드를 가리지 않으므로 나중에 전용 스레드로 옮길 수 있습니다.
        struct StreamRing {
            detail::OggStream source;      // 채우는 쪽 전용
            std::vector<float> frames;     // capacity × 스테레오
            uint64_t capacity = 0;
            std::atomic<uint64_t> written{ 0 };
            std::atomic<uint64_t> readPos{ 0 };
            std::atomic<bool> eof{ false };
        };

        void fillStream(StreamRing& r) {
            if (r.eof.load(std::memory_order_relaxed)) { return; }
            uint64_t w = r.written.load(std::memory_order_relaxed);
            uint64_t space = r.capacity - (w - r.readPos.load(std::memory_order_acquire));
            while (space > 0) {
                const uint64_t slot = w % r.capacity;
                const uint64_t part = std::min(space, r.capacity - slot);   // 끝에서 감기 전까지
                const uint64_t n = r.source.read(r.frames.data() + slot * CHANNELS, part);
                w += n;
                space -= n;
                r.written.store(w, std::memory_order_release);
                if (r.source.ended()) {
                    r.eof.store(true, std::memory_order_release);
                    return;
                }
                if (n < part) { return; }   // 변환기가 진전 없이 멈춤. 다음 차례에 다시
            }
        }

        // ---------------------------------------------------------------- 음성 노드
        // 입력 0, 출력 1. 음원을 커서부터 내보내고, 끝나면 무음을 내며 done 을 세웁니다.
        // STREAM 은 링 버퍼에서 읽습니다. 채워진 게 모자라면(채우는 쪽이 늦음) 모자란 만큼 무음을 내고 끝내지는 않습니다.
        // ADPCM 은 출력 버퍼에 바로 풉니다. 앞 샘플의 상태를 이어받아야 하므로 채널별 상태를 들고 다니며,
        // 블록 첫 프레임에서는 머리글에서 다시 읽습니다. 커서는 0 부터 앞으로만 갑니다(임의 위치로 옮기려면 블록 머리부터 풀어 와야 함).
        // sound·cursor 는 붙이기 전에 메인 스레드가 쓰고, 붙은 뒤에는 오디오 스레드만 씁니다.
        struct Voice {
            ma_node_base base;   // 반드시 첫 멤버
            const detail::SoundData* sound = nullptr;
            uint64_t cursor = 0;
            detail::AdpcmState adpcm[2];
            StreamRing* stream = nullptr;   // STREAM 일 때만
            std::atomic<bool> done{ false };
            // 메인 스레드 전용
            SharedPtr<detail::SoundData> hold;
            std::unique_ptr<StreamRing> streamOwner;
            bool initialized = false;
        };

        /// 링 버퍼에서 최대 cap 프레임을 읽고 읽은 수를 돌려줍니다. 원본이 끝났고 다 읽었으면 *ended 를 세웁니다.
        ma_uint32 readStream(StreamRing& r, float* out, ma_uint32 cap, bool* ended) {
            const bool eof = r.eof.load(std::memory_order_acquire);   // written 보다 먼저: eof 를 봤으면 마지막 written 도 보임
            const uint64_t w = r.written.load(std::memory_order_acquire);
            const uint64_t rp = r.readPos.load(std::memory_order_relaxed);
            const ma_uint32 n = static_cast<ma_uint32>(std::min<uint64_t>(w - rp, cap));
            const uint64_t slot = rp % r.capacity;
            const uint64_t first = std::min<uint64_t>(n, r.capacity - slot);
            std::memcpy(out, r.frames.data() + slot * CHANNELS, size_t(first) * CHANNELS * sizeof(float));
            std::memcpy(out + first * CHANNELS, r.frames.data(), size_t(n - first) * CHANNELS * sizeof(float));
            r.readPos.store(rp + n, std::memory_order_release);
            *ended = eof && rp + n == w;
            return n;
        }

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
            if (s->storage == SoundStorage::STREAM) {
                bool ended = false;
                const ma_uint32 n = readStream(*v->stream, out[0], cap, &ended);
                std::memset(out[0] + size_t(n) * CHANNELS, 0, size_t(cap - n) * CHANNELS * sizeof(float));
                if (ended) { v->done.store(true, std::memory_order_release); }
                return;
            }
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
            uint64_t streamFrames = 0;                        // 스트리밍 링 버퍼 프레임 수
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
#if defined(YR_PLATFORM_WEB) && !defined(MA_ENABLE_AUDIO_WORKLETS) && !defined(__EMSCRIPTEN_PTHREADS__)
            // 웹(ScriptProcessorNode)은 이 콜백이 메인 스레드에서 돕니다. 탭이 가려지면 rAF(collect)는 멈추지만 오디오는 계속 돌므로
            // 여기서도 채웁니다. 같은 스레드라 busy 목록을 봐도 안전합니다. AudioWorklet·pthread 로 가면 이 전제가 깨지므로 막아 둠.
            for (Voice* v : s->busy) {
                if (v->stream) { fillStream(*v->stream); }
            }
#endif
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
        if (storage == SoundStorage::STREAM) {
            // 머리만 확인합니다. 열 수 없는 파일을 재생 때가 아니라 지금 알리기 위함입니다.
            detail::OggStream::Info info;
            if (!detail::OggStream::probe(assetPath, &info)) { return {}; }
            auto data = makeShared<detail::SoundData>();
            data->storage = storage;
            data->frameCount = info.sampleRate ? info.frames * state->sampleRate / info.sampleRate : 0;
            data->path = assetPath;
            Sound s;
            s.data = std::move(data);
            return s;
        }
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
        s->streamFrames = std::max<uint64_t>(1024, uint64_t(double(config.sampleRate) * config.streamBufferSeconds));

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
            v->stream = nullptr;
            v->streamOwner.reset();
            state->idle.push_back(v);
            busy[i] = busy.back();
            busy.pop_back();
        }
        for (Voice* v : busy) {
            if (v->stream) { fillStream(*v->stream); }
        }
    }

    void Audio::free() {
        delete state;
        state = nullptr;
    }

    void Audio::play(const Sound& sound, uint32_t submix) {
        if (!state || !sound || submix >= state->submixes.size()) { return; }
        // 스트리밍은 파일을 열고 링 버퍼를 한 번 가득 채운 뒤 붙입니다.
        std::unique_ptr<StreamRing> ring;
        if (sound.data->storage == SoundStorage::STREAM) {
            ring = std::make_unique<StreamRing>();
            if (!ring->source.open(sound.data->path.c_str(), state->sampleRate)) { return; }
            ring->capacity = state->streamFrames;
            ring->frames.resize(size_t(ring->capacity) * CHANNELS);
            fillStream(*ring);
        }
        Voice* v = acquireVoice();
        if (!v) { return; }
        v->streamOwner = std::move(ring);
        v->stream = v->streamOwner.get();
        v->hold = sound.data;
        v->sound = v->hold.get();
        v->cursor = 0;   // 0 에서 시작하므로 ADPCM 상태는 첫 블록 머리글에서 읽힘
        v->done.store(false, std::memory_order_relaxed);
        // 붙이는 순간부터 오디오 스레드가 읽습니다. 위의 쓰기는 붙이기의 원자 연산이 내보냅니다.
        if (ma_node_attach_output_bus(&v->base, 0, &state->submixes[submix]->base, 0) != MA_SUCCESS) {
            LOGWITH("Failed to attach voice to submix", submix);
            v->hold.reset();
            v->stream = nullptr;
            v->streamOwner.reset();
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
