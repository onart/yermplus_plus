// pcmstream 블록(앱 요청 E2): Audio::openPcmStream·PcmStream 을 실제 오디오 장치로 자기 검사합니다. 그림은 지우기 색뿐입니다.
// 첫 update 에서 아래를 차례로(잠을 섞어, 2 초 남짓) 확인합니다. 장치를 못 열었으면(Audio::sampleRate() == 0) GpuTest::skipped("AUDIO").
//   ① 잘못된 인자(레이트 0·채널 0·범위 밖 서브믹스)는 빈 핸들.
//   ② 44.1kHz 모노 S16, 링 0.2 초: 기다리지 않는 쓰기로 1 초어치를 주면 링 크기쯤만 들어가고 남은 양도 그쯤.
//   ③ 0.5 초 동안 막는 쓰기로 채우면 재생 위치가 지난 시간 × 44100 의 40~120 % 이고, 써 넣은 양보다 크지 않음.
//   ④ pause 동안 위치가 멈추고(isPaused), resume 뒤 다시 늚.
//   ⑤ flush 뒤 위치·남은 양이 0 이고, 바로 다시 쓸 수 있음.
//   ⑥ 작업 스레드에서 48kHz 스테레오 F32(링 0.1 초)를 열고 200ms 막는 쓰기: 받아들인 양이 (0.1 + 0.2) 초어치쯤, 걸린 시간 150~400ms,
//      위치가 늘고, 그 스레드에서 놓음.
//   ⓪ 소리를 내기 전에는 장치가 돌지 않고(웹은 돎), ①의 실패도 돌리지 않음. ②에서 열면 돎(앱 요청 E32).
//   ④-2 장치를 멈춰 두면(android 의 안 보이는 동안과 같은 길) 위치가 멈추고 링이 차면 쓰기가 0, 풀면 이어서 늚.
//   ⑦ 재생 중에 핸들을 놓아도 됨(빈 핸들이 되고 이후 부름은 아무것도 안 함).
//   ⑧ 기본 출력 장치가 바뀌었다고 알리면(windows 의 알림과 같은 길) 다음 tick 에 장치를 다시 열고, 위치가 이어서 늘고, 전체 음량이 남음.
//      장치를 정말 바꾸는 것은 사람 손으로만 봄. 웹은 뺌(다시 연 장치는 손짓이 있어야 소리가 남).
// 소리는 440Hz 사인(작게)이라 들으면 삐 소리가 납니다. 귀로 듣는 확인은 이 블록 밖입니다.
#if defined(YR_AUDIO)   // YERM_AUDIO 를 끄면 블록이 없음
#include "yr_gputest.h"
#include "../../src/audio/yr_audio.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_system.h"
#include "../../src/core/yr_thread_pool.h"
#include "../../src/core/yr_time.h"
#include <cmath>

namespace yr {
    namespace {
        struct WorkerResult {
            bool opened = false;
            uint32_t accepted = 0;
            int64_t elapsedMs = 0;
            uint64_t position = 0;
            bool releasedEmpty = false;
        };

        class PcmStreamBlock final : public GpuTestBlock, public PassRecorder {
        public:
            ~PcmStreamBlock() override {
                if (node) { node->setRecorder(nullptr); }
            }

            RenderPassCreationOptions passOptions() const override {
                RenderPassCreationOptions o;
                o.color[0].format = TextureFormat::RGBA8_UNORM;
                // 8비트로 딱 떨어지는 값(102·51·153 / 255): 반올림 경계(0.3 = 76.5)면 기기마다 1 차이가 남
                o.color[0].clear[0] = 0.4f;
                o.color[0].clear[1] = 0.2f;
                o.color[0].clear[2] = 0.6f;
                o.color[0].clear[3] = 1.0f;
                return o;
            }

            bool setup(PassGraph& target) override {
                node = &target;
                target.setRecorder(this);
                return true;
            }

            void record(RenderPass& pass) override { (void)pass; }

            void update(uint32_t frame) override {
                (void)frame;
                if (ran) {
                    if (reopening) { checkReopen(); }
                    return;
                }
                ran = true;
                const uint32_t graphRate = Audio::sampleRate();
                if (graphRate == 0) {
                    YR_LOG("[pcmstream] no audio device: not checked\n");
                    skippedAudio = true;
                    GpuTest::skipped("AUDIO");
                    return;
                }
                YR_LOG("[pcmstream] graph rate %u\n", graphRate);

                // ① 잘못된 인자
                if (Audio::openPcmStream(PcmStreamOptions(0, 0, 1, PcmFormat::S16))) { fail("rate 0 opened"); }
                if (Audio::openPcmStream(PcmStreamOptions(0, 44100, 0, PcmFormat::S16))) { fail("channels 0 opened"); }
                if (Audio::openPcmStream(PcmStreamOptions(Audio::submixCount(), 44100, 1, PcmFormat::S16))) { fail("bad submix opened"); }

                // ② 기다리지 않는 쓰기는 링 크기쯤만
                constexpr uint32_t RATE = 44100;
                Array<int16_t> tone(RATE * 2);   // 2 초 모노
                for (uint32_t i = 0; i < tone.size(); ++i) {
                    tone[i] = int16_t(2000.0 * std::sin(6.283185307179586 * 440.0 * double(i) / double(RATE)));
                }
#if defined(YR_PLATFORM_WEB)
                constexpr bool RUNS_BEFORE_SOUND = true;
#else
                constexpr bool RUNS_BEFORE_SOUND = false;
#endif
                if (detail::audioDeviceRunning() != RUNS_BEFORE_SOUND) { fail("device state before the first sound"); }
                PcmStreamOptions opts(0, RATE, 1, PcmFormat::S16);
                opts.bufferSeconds = 0.2f;
                PcmStream s = Audio::openPcmStream(opts);
                if (!s) {
                    fail("open 44100 mono s16");
                    return;
                }
                if (!detail::audioDeviceRunning()) { fail("device not started by the first stream"); }
                const TimePoint t0 = TimePoint::now();
                const uint32_t first = s.write(tone.data(), RATE, 0);
                const uint64_t ring = uint64_t(double(graphRate) * 0.2);
                YR_LOG("[pcmstream] non-blocking write accepted %u of %u, queued %llu (ring %llu)\n",
                    first, RATE, (unsigned long long)s.queuedFrames(), (unsigned long long)ring);
                if (first < RATE * 15 / 100 || first > RATE * 30 / 100) { fail("non-blocking write not about the ring size"); }
                if (s.queuedFrames() == 0 || s.queuedFrames() > ring) { fail("queued after fill"); }

                // ③ 막는 쓰기로 0.5 초
                uint64_t total = first;
                while (TimePoint::now() - t0 < Duration::ms(500)) {
                    const uint32_t at = uint32_t(total % RATE);
                    total += s.write(tone.data() + at, RATE - at, 20);
                }
                const double elapsed = (TimePoint::now() - t0).seconds();
                const uint64_t pos = s.position();
                YR_LOG("[pcmstream] after %.3f s: position %llu (expected ~%.0f), written %llu\n",
                    elapsed, (unsigned long long)pos, elapsed * RATE, (unsigned long long)total);
                if (double(pos) < elapsed * RATE * 0.4 || double(pos) > elapsed * RATE * 1.2) { fail("position not about real time"); }
                if (pos > total) { fail("position beyond written"); }

                // ④ 일시정지
                s.pause();
                sleepFor(Duration::ms(40));   // 돌던 장치 주기가 끝나게
                const uint64_t p0 = s.position();
                sleepFor(Duration::ms(150));
                const uint64_t p1 = s.position();
                if (!s.isPaused()) { fail("isPaused false after pause"); }
                if (p1 != p0) { fail("position moved while paused"); }
                s.resume();
                sleepFor(Duration::ms(100));
                const uint64_t p2 = s.position();
                YR_LOG("[pcmstream] pause %llu -> %llu, resume -> %llu\n", (unsigned long long)p0, (unsigned long long)p1, (unsigned long long)p2);
                if (s.isPaused() || p2 <= p1) { fail("did not resume"); }

                // ④-2 장치 멈춤
                detail::suspendAudioDevice(true);
                if (detail::audioDeviceRunning()) { fail("device running while suspended"); }
                while (s.write(tone.data(), RATE / 10, 0) != 0) {}   // 링을 채움
                const uint64_t d0 = s.position();
                sleepFor(Duration::ms(150));
                const uint64_t d1 = s.position();
                if (d1 != d0) { fail("position moved while the device is suspended"); }
                if (s.write(tone.data(), RATE / 10, 20) != 0) { fail("full ring accepted a write while suspended"); }
                detail::suspendAudioDevice(false);
                if (!detail::audioDeviceRunning()) { fail("device did not restart"); }
                sleepFor(Duration::ms(100));
                const uint64_t d2 = s.position();
                YR_LOG("[pcmstream] suspend %llu -> %llu, restart -> %llu\n", (unsigned long long)d0, (unsigned long long)d1, (unsigned long long)d2);
                if (d2 <= d1) { fail("position did not continue after restart"); }

                // ⑤ flush
                s.flush();
                sleepFor(Duration::ms(50));   // 오디오 스레드가 한 번 돌아 건너뛰게
                YR_LOG("[pcmstream] after flush: position %llu queued %llu\n",
                    (unsigned long long)s.position(), (unsigned long long)s.queuedFrames());
                if (s.position() != 0 || s.queuedFrames() != 0) { fail("flush did not clear"); }
                const uint32_t again = s.write(tone.data(), RATE / 10, 0);
                if (again == 0) { fail("write after flush"); }

                // ⑥ 작업 스레드에서 열고 쓰고 놓기
                {
                    WorkerResult r;
                    WorkerResult* rp = &r;
                    ThreadPool pool(1);
                    const ThreadPool::Ticket t = pool.post([rp]() -> variant8 {
                        constexpr uint32_t WRATE = 48000;
                        Array<float> st(size_t(WRATE) * 2);   // 0.5 초 스테레오
                        for (uint32_t i = 0; i < WRATE / 2; ++i) {
                            const float v = 0.06f * float(std::sin(6.283185307179586 * 440.0 * double(i) / double(WRATE)));
                            st[size_t(i) * 2] = v;
                            st[size_t(i) * 2 + 1] = v;
                        }
                        PcmStreamOptions o(0, WRATE, 2, PcmFormat::F32);
                        o.bufferSeconds = 0.1f;
                        PcmStream ws = Audio::openPcmStream(o);
                        rp->opened = static_cast<bool>(ws);
                        if (!ws) { return variant8(); }
                        const TimePoint w0 = TimePoint::now();
                        rp->accepted = ws.write(st.data(), WRATE / 2, 200);
                        rp->elapsedMs = (TimePoint::now() - w0).milliseconds();
                        rp->position = ws.position();
                        ws = PcmStream();
                        rp->releasedEmpty = !ws;
                        return variant8();
                    });
                    pool.finish(t);
                    YR_LOG("[pcmstream] worker: opened %d accepted %u in %lld ms, position %llu\n",
                        int(r.opened), r.accepted, (long long)r.elapsedMs, (unsigned long long)r.position);
                    if (!r.opened) { fail("worker open"); }
                    else {
                        if (r.accepted < 48000 * 20 / 100 || r.accepted > 48000 * 45 / 100) { fail("worker blocking write amount"); }
                        if (r.elapsedMs < 150 || r.elapsedMs > 400) { fail("worker blocking write time"); }
                        if (r.position == 0) { fail("worker position"); }
                        if (!r.releasedEmpty) { fail("worker release"); }
                    }
                }

                // ⑦ 재생 중에 놓기
                s.write(tone.data(), RATE / 10, 0);
                s = PcmStream();
                if (s) { fail("handle not empty after release"); }
                s.pause();
                if (s.write(tone.data(), 100, 0) != 0 || s.position() != 0) { fail("empty handle did something"); }
#if defined(YR_PLATFORM_WEB)
                checked = true;
#else
                // ⑧ 장치 다시 열기 — 확인은 다음 tick
                PcmStreamOptions ro(0, RATE, 1, PcmFormat::S16);
                ro.bufferSeconds = 1.0f;
                reopening = Audio::openPcmStream(ro);
                if (!reopening) {
                    fail("open for the reopen check");
                    return;
                }
                reopening.write(tone.data(), RATE, 0);
                Audio::setMasterVolume(0.5f);
                detail::audioDeviceChanged();
#endif
            }

            bool busy() const override { return static_cast<bool>(reopening); }

            bool passed() const override {
                if (skippedAudio) { return true; }
                if (!checked && ok) { YR_LOG("[pcmstream] FAIL: not checked\n"); return false; }
                return ok;
            }

        private:
            void checkReopen() {
                if (!detail::audioDeviceRunning()) { fail("device did not reopen"); }
                const uint64_t r0 = reopening.position();
                sleepFor(Duration::ms(100));
                const uint64_t r1 = reopening.position();
                YR_LOG("[pcmstream] after the reopen %llu -> %llu, master %.2f\n", (unsigned long long)r0, (unsigned long long)r1, double(Audio::masterVolume()));
                if (r1 <= r0) { fail("position did not continue after the reopen"); }
                if (Audio::masterVolume() != 0.5f) { fail("master volume lost by the reopen"); }
                Audio::setMasterVolume(1.0f);
                reopening = PcmStream();
                checked = true;
            }

            void fail(const char* what) {
                YR_LOG("[pcmstream] FAIL: %s\n", what);
                ok = false;
            }

            PassGraph* node = nullptr;
            PcmStream reopening;   // ⑧ 을 기다리는 동안
            bool ran = false;
            bool checked = false;
            bool skippedAudio = false;
            bool ok = true;
        };
    }

    GpuTestBlock* createPcmStreamBlock() { return new PcmStreamBlock; }
}
#endif // YR_AUDIO
