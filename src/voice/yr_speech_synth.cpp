#include "yr_speech_synth.h"

#include <cmath>

namespace yr {

    namespace {
        using detail::PhonemeData;
        using detail::PhonemeKind;
        using detail::phonemeData;

        constexpr double PI = 3.14159265358979323846;
        constexpr float NASAL_POLE_HZ = 290.0f;     // 콧길의 극. 영점이 같은 자리면 서로 지워져 콧소리가 없음
        constexpr float NASAL_MURMUR_ZERO_HZ = 450.0f;
        constexpr float NASAL_WIDTH = 100.0f;
        constexpr float NG_DIP_HZ = 1010.0f;        // ㅇ 받침의 골. 없으면 ㄴ·ㄹ 받침처럼 들림
        constexpr float NG_DIP_WIDTH = 300.0f;      // 골이 파이는 만큼의 극 폭
        constexpr float OPEN_NEUTRAL = 0.55f;
        constexpr double OUTPUT_GAIN = 0.30;
        constexpr double BREATH_GAIN = 0.220;       // 숨 세기 1 의 실효값(공명 필터 앞)
        constexpr double VOICE_NOISE_GAIN = 0.0030; // 울리는 동안 늘 깔리는 높은 숨소리(3~9 kHz). 없으면 닿소리의 잡음만 높은 데 있어 따로 떨어져 들림
        constexpr float TAIL_MS = 60.0f;

        bool vowelLike(PhonemeKind k) { return k == PhonemeKind::VOWEL || k == PhonemeKind::GLIDE; }
        bool voiceless(const PhonemeData& d) { return d.voicing <= 0.0f; }
        /// 울리는 두 소리의 세기를 잇는 폭의 절반. 입술·혀가 뚜렷이 닿는 소리는 짧고 반홀소리·받침 ㄹ 은 김.
        float edgeMS(const PhonemeData& a, const PhonemeData& b) {
            if (a.kind == PhonemeKind::STOP || b.kind == PhonemeKind::STOP || &a == &phonemeData(Phoneme::R) || &b == &phonemeData(Phoneme::R)) { return 5.0f; }
            if (a.kind == PhonemeKind::NASAL || b.kind == PhonemeKind::NASAL) { return 9.0f; }
            return 25.0f;
        }
        float minOf(float a, float b) { return a < b ? a : b; }
        float maxOf(float a, float b) { return a > b ? a : b; }
        double clampOf(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

        /// 혀끝·혓날로 내는 닿소리. 이웃 홀소리의 둘째 공명을 가운데로 끌어당김
        bool coronal(Phoneme p) { return (p >= Phoneme::T && p <= Phoneme::TH) || (p >= Phoneme::C && p <= Phoneme::CH) || p == Phoneme::D || p == Phoneme::DJ || p == Phoneme::T_END || (p >= Phoneme::S && p <= Phoneme::SSH) || p == Phoneme::N || p == Phoneme::R || p == Phoneme::L; }
        /// ㅗ·ㅜ 처럼 입술이 둥근 소리
        bool rounded(Phoneme p) { return p == Phoneme::O || p == Phoneme::U || p == Phoneme::W; }
        /// 이어 말할 때 이웃에 물든 홀소리의 공명. 이 파일의 「녹음」은 이 표를 맞추려고 한 사람이 읽은 낱말을 잰 것입니다(저장소에는 없음).
        struct Aim { float formant[3]; };

        /// 음소 하나의 때(밀리초).
        struct Span {
            float start;     ///< 앞 소리에서 넘어오는 자리
            float release;   ///< 터지거나 떨어지는 자리 — 다음 홀소리로 이어 가기 시작
            float noiseEnd;
            float end;
        };
    }

    SpeechSynth::SpeechSynth(uint32_t rate) : rate_(rate < 8000 ? 8000 : (rate > 192000 ? 192000 : rate)), tickFrames_((rate_ + 500) / 1000) {}

    void SpeechSynth::addKey(Channel channel, float ms, float value, Ease ease) {
        Array<Key>& keys = keys_[channel];
        // 짧은 음소에서 앞 꺾은점보다 이른 자리가 나올 수 있음 — 같은 때로 당김
        if (!keys.empty() && ms < keys.back().ms) { ms = keys.back().ms; }
        keys.pushBack(Key{ ms, value, ease });
    }

    void SpeechSynth::stepKey(Channel channel, float ms, float value) {
        if (!keys_[channel].empty()) { addKey(channel, ms, keys_[channel].back().value); }
        addKey(channel, ms, value);
    }

    void SpeechSynth::setResonator(Filter* f, double hz, double width) const {
        const double r = exp(-PI * width / rate_);
        f->c = -r * r;
        f->b = 2.0 * r * cos(2.0 * PI * hz / rate_);
        f->a = 1.0 - f->b - f->c;
    }

    void SpeechSynth::start(const PhonemeNote* notes, uint32_t count, const VocalProfile& profile) {
        profile_ = profile;
        const float speed = maxOf(profile.speed, 0.1f);
        const float formantScale = 1.0f / maxOf(profile.tractLength, 0.3f);
        for (uint32_t c = 0; c < CHANNEL_COUNT; ++c) {
            keys_[c].clear();
            cursor_[c] = 0;
        }

        // ---- 때 정하기
        Array<Span> spans;
        spans.reserve(count);
        float now = 0.0f;
        for (uint32_t i = 0; i < count; ++i) {
            const PhonemeData& d = phonemeData(notes[i].phoneme);
            float hold = d.durationMS, noise = d.noiseMS, breath = d.breathMS;
            if (d.kind == PhonemeKind::BREATH) { hold = 0.0f; }
            // 거센소리 뒤의 홀소리는 숨이 먹은 만큼 짧음
            if (d.kind == PhonemeKind::VOWEL && i > 0) { hold = maxOf(hold - 0.35f * phonemeData(notes[i - 1].phoneme).breathMS, hold * 0.6f); }
            // 말머리의 튕기는 ㄹ 은 혀를 대고 시작하므로 조금 김. 많이 늘이면 받침 ㄹ(혀를 댄 채 내는 소리)로 들림
            if (notes[i].phoneme == Phoneme::R && (i == 0 || notes[i - 1].phoneme == Phoneme::PAUSE)) { hold *= 1.6f; }
            // 홀소리 사이의 ㅇ 은 받침일 때보다 짧게 스침
            if (notes[i].phoneme == Phoneme::NG && i + 1 < count && vowelLike(phonemeData(notes[i + 1].phoneme).kind)) { hold *= 0.67f; }
            // 콧소리 뒤의 울리는 터짐소리는 콧소리가 터질 때까지 이어져 막힌 동안이 거의 없음(녹음의 「잠겨」·「동굴」)
            if (d.kind == PhonemeKind::STOP && d.voicing > 0.0f && i > 0 && phonemeData(notes[i - 1].phoneme).kind == PhonemeKind::NASAL) { hold *= 0.4f; }
            // 닿소리 뒤의 ㅜ 반홀소리(쇠·과)는 짧음
            if (notes[i].phoneme == Phoneme::W && i > 0 && !vowelLike(phonemeData(notes[i - 1].phoneme).kind) && notes[i - 1].phoneme != Phoneme::PAUSE && phonemeData(notes[i - 1].phoneme).formant[1] > 1000.0f) { hold *= notes[i - 1].phoneme == Phoneme::SH || notes[i - 1].phoneme == Phoneme::SSH ? 0.35f : 0.65f; }
            // 닿소리 뒤의 ㅑ·ㅕ·ㅛ·ㅠ 에서는 ㅣ 가 스치기만 함(녹음의 「편」). 길면 「병」이 「비응」처럼 갈라져 들림
            if (notes[i].phoneme == Phoneme::J && i > 0 && !vowelLike(phonemeData(notes[i - 1].phoneme).kind) && notes[i - 1].phoneme != Phoneme::PAUSE) { hold *= voiceless(phonemeData(notes[i - 1].phoneme)) ? 0.15f : 0.5f; }
            // 뒤쪽 홀소리 앞의 ㄱ 은 숨이 긺(녹음의 「공」·「겅」 60~68 ms)
            if (notes[i].phoneme == Phoneme::K && i + 1 < count && (rounded(notes[i + 1].phoneme) || notes[i + 1].phoneme == Phoneme::EO)) { breath += 16.0f; }
            // 겹친 ㄹㄹ·ㄴㄴ·ㅁㅁ 은 혀나 입술을 떼지 않고 한 번 길게
            const bool sonorant = d.kind == PhonemeKind::NASAL || d.kind == PhonemeKind::LIQUID;
            if (sonorant && i > 0 && notes[i - 1].phoneme == notes[i].phoneme) { hold *= 0.4f; }
            const float natural = hold + noise + breath;
            float scale = 1.0f / speed;
            if (notes[i].durationMS > 0.0f && natural > 0.0f) { scale = notes[i].durationMS / natural; }
            Span s;
            s.start = now;
            s.release = now + hold * scale;
            if (d.kind == PhonemeKind::FRICATIVE) { s.release = now + noise * scale; }
            s.noiseEnd = now + (hold + noise) * scale;
            s.end = now + natural * scale;
            spans.pushBack(s);
            now = s.end;
        }
        length_ = uint64_t(double(now + TAIL_MS) * rate_ / 1000.0);
        if (count == 0) { length_ = 0; }

        // ---- 이웃에 물든 홀소리(녹음한 문장에서 잰 값). 글자마다 제 자리까지 다녀오면 「여」가 「이어」, 「쇠」가 「수에」처럼 들림
        const PhonemeData& rest = phonemeData(Phoneme::PAUSE);
        const Aim restAim = { { rest.formant[0], rest.formant[1], rest.formant[2] } };
        Array<Aim> aims;
        aims.reserve(count);
        for (uint32_t i = 0; i < count; ++i) {
            const PhonemeData& d = phonemeData(notes[i].phoneme);
            Aim aim = { { d.formant[0], d.formant[1], d.formant[2] } };
            const Phoneme p = notes[i].phoneme;
            const Phoneme prev = i > 0 ? notes[i - 1].phoneme : Phoneme::PAUSE;
            const Phoneme next = i + 1 < count ? notes[i + 1].phoneme : Phoneme::PAUSE;
            const bool afterStop = i > 1 && prev == Phoneme::J && !vowelLike(phonemeData(notes[i - 2].phoneme).kind) && notes[i - 2].phoneme != Phoneme::PAUSE;
            if (p == Phoneme::J && prev != Phoneme::PAUSE && !vowelLike(phonemeData(prev).kind) && vowelLike(phonemeData(next).kind)) {
                // 닿소리 뒤의 ㅣ 는 터질 때의 숨 속에서 거의 끝나 울리기 시작할 때는 벌써 다음 홀소리에 가까움(녹음의 「병」·「경」 F2 1370·1220)
                const PhonemeData& v = phonemeData(next);
                const float remain = voiceless(phonemeData(prev)) ? 0.35f : 0.60f;
                for (int k = 0; k < 3; ++k) { aim.formant[k] = v.formant[k] + (k == 0 ? 0.4f * remain : remain) * (d.formant[k] - v.formant[k]); }
            }
            else if (p == Phoneme::EO) {
                if (afterStop) { aim.formant[1] = 950.0f; }
                else if (prev == Phoneme::J) { aim = { { 480.0f, 1450.0f, 2450.0f } }; }
                else { aim.formant[1] += (coronal(prev) ? 150.0f : 0.0f) + (coronal(next) ? 150.0f : 0.0f); }
            }
            else if (p == Phoneme::E && prev != Phoneme::PAUSE) { aim.formant[1] = prev == Phoneme::W && i > 1 && coronal(notes[i - 2].phoneme) ? 1700.0f : 1980.0f; }
            else if (p == Phoneme::I && prev == Phoneme::NG) { aim = { { 400.0f, 2100.0f, 2620.0f } }; }
            // 혓날 닿소리 뒤의 ㅜ 는 혀가 앞에 남음
            else if (p == Phoneme::U && prev >= Phoneme::C && prev <= Phoneme::DJ && prev != Phoneme::B && prev != Phoneme::G) { aim.formant[1] = 1000.0f; }
            // ㅇ 에서 이어지는 닫힌 홀소리에는 콧소리가 남아 첫째 공명이 덜 내려감
            else if ((p == Phoneme::EU || p == Phoneme::U) && prev == Phoneme::NG) { aim.formant[0] = 400.0f; }
            else if (p == Phoneme::EU && next == Phoneme::L) { aim.formant[1] = 1600.0f; }
            // ㄹ 받침 앞의 ㅣ 는 둘째·셋째가 모임(녹음의 「필」·「길」·「틸」)
            else if (p == Phoneme::I && next == Phoneme::L) { aim = { { 350.0f, 1980.0f, 2480.0f } }; }
            else if (p == Phoneme::I && prev == Phoneme::W) { aim = { { 310.0f, 2080.0f, 2700.0f } }; }
            else if (p == Phoneme::W && coronal(prev)) {
                // 쇠·쉬·줘: 입술만 둥글고 혀는 앞 닿소리 자리에 있어 둘째 공명이 내려가지 않음
                const bool front = prev >= Phoneme::SH && prev <= Phoneme::SSH;
                aim = { { 320.0f, front ? 2080.0f : 1550.0f, front ? 2650.0f : 2250.0f } };
            }
            // ㅇ 앞의 홀소리는 미리 혀 뒤쪽으로 물듦(녹음의 「정」 900 / 「전」 1240, 「생」 2150 / 「샌」 1750)
            if (next == Phoneme::NG) {
                if (p == Phoneme::A) { aim.formant[1] = 1130.0f; }
                else if (p == Phoneme::EO) { aim.formant[1] = afterStop ? 900.0f : prev == Phoneme::J ? 1050.0f : 880.0f; }
                else if (p == Phoneme::O) { aim.formant[0] = 430.0f; }
                else if (p == Phoneme::E) { aim.formant[1] = 2130.0f; }
                else if (p == Phoneme::I) { aim.formant[0] = 400.0f; }
            }
            aims.pushBack(aim);
        }

        // ---- 채널의 첫 값
        addKey(VOICING, 0, 0);
        addKey(BREATH, 0, 0);
        addKey(TILT, 0, 3);
        addKey(OPEN, 0, OPEN_NEUTRAL);
        addKey(NOISE1, 0, 0);
        addKey(NOISE2, 0, 0);
        addKey(NOISE1_HZ, 0, 2000);
        addKey(NOISE1_WIDTH, 0, 1000);
        addKey(NOISE2_HZ, 0, 2000);
        addKey(NOISE2_WIDTH, 0, 1000);
        addKey(NASAL_ZERO, 0, NASAL_POLE_HZ);
        addKey(NASAL_POLE, 0, NASAL_POLE_HZ);
        addKey(NASAL_POLE_WIDTH, 0, NASAL_WIDTH);
        addKey(PITCH_ONSET, 0, 0);

        for (uint32_t i = 0; i < count; ++i) {
            const PhonemeData& d = phonemeData(notes[i].phoneme);
            const Span& s = spans[i];
            const PhonemeData& before = i > 0 ? phonemeData(notes[i - 1].phoneme) : rest;
            const PhonemeData& after = i + 1 < count ? phonemeData(notes[i + 1].phoneme) : rest;

            addKey(LOUDNESS, s.start + 5.0f, notes[i].loudness);
            addKey(LOUDNESS, s.end - 5.0f, notes[i].loudness);

            if (d.kind == PhonemeKind::PAUSE) { continue; }

            // ---- 공명
            if (vowelLike(d.kind)) {
                for (int k = 0; k < 3; ++k) {
                    // 앞이 닿소리면 그 터지는 자리에서, 홀소리면 경계의 앞뒤 절반씩 이어 감.
                    // 첫째 공명(입 벌림)은 40 ms 안에 끝나고, 둘째·셋째는 홀소리 속에서 오래 움직임 — 일찍 멈추면 첫소리가 따로 떨어져 들림
                    const bool openSlow = i > 0 && notes[i - 1].phoneme == Phoneme::R && (i == 1 || voiceless(phonemeData(notes[i - 2].phoneme)));
                    const float beforeMS = k == 0 ? (openSlow ? 50.0f : minOf(before.transitionMS, 40.0f)) : before.transitionMS;
                    const float afterMS = k == 0 && after.kind != PhonemeKind::LIQUID ? minOf(after.transitionMS, 40.0f) : (k == 0 && &after == &phonemeData(Phoneme::R) ? 18.0f : (&after == &phonemeData(Phoneme::NG) ? 0.8f : after.kind == PhonemeKind::NASAL ? 1.4f : 0.7f) * after.transitionMS);
                    float in = s.start, out = s.end;
                    const bool glided = notes[i].phoneme == Phoneme::J && i > 0 && voiceless(before) && before.kind != PhonemeKind::PAUSE;
                    if (vowelLike(before.kind)) { in += 0.5f * maxOf(d.transitionMS, before.transitionMS); }
                    else if (glided) { in = s.start + 2.0f; }
                    else if (before.kind != PhonemeKind::PAUSE) { in = spans[i - 1].release + beforeMS; }
                    if (vowelLike(after.kind)) { out -= 0.5f * maxOf(d.transitionMS, after.transitionMS); }
                    else if (after.kind != PhonemeKind::PAUSE) { out -= afterMS; }
                    // 같은 홀소리가 이어지면(높이만 바뀌는 한 소리) 그 사이에 꺾은점을 두지 않음 — 닿소리에서 오는 움직임이 끝까지 감
                    const bool sameBefore = i > 0 && notes[i - 1].phoneme == notes[i].phoneme;
                    const bool sameAfter = i + 1 < count && notes[i + 1].phoneme == notes[i].phoneme;
                    if (sameAfter) { out = s.end; }
                    if (in > out) { in = out = minOf(maxOf(0.5f * (in + out), s.start), s.end); }
                    if (!sameBefore) { addKey(Channel(F1 + k), in, aims[i].formant[k] * formantScale, vowelLike(before.kind) || (openSlow && k == 0) ? Ease::SMOOTH : (k == 0 ? Ease::OUT : Ease::LINEAR)); }
                    if (!sameAfter) { addKey(Channel(F1 + k), out, aims[i].formant[k] * formantScale); }
                    // 숨이 끝나 성대가 울리기 시작하면 폭이 좁아짐
                    addKey(Channel(B1 + k), s.start + 15.0f, d.bandwidth[k]);
                    addKey(Channel(B1 + k), s.end - 10.0f, d.bandwidth[k]);
                }
            }
            else if (d.kind != PhonemeKind::BREATH) {
                // 가장 가까운 홀소리(쉼을 넘지 않음). 한쪽에 없으면 다른 쪽을 씀
                const Aim* left = nullptr;
                const Aim* right = nullptr;
                for (uint32_t j = i; j-- > 0 && !left;) {
                    const PhonemeData& n = phonemeData(notes[j].phoneme);
                    if (n.kind == PhonemeKind::PAUSE) { break; }
                    if (vowelLike(n.kind)) { left = &aims[j]; }
                }
                for (uint32_t j = i + 1; j < count && !right; ++j) {
                    const PhonemeData& n = phonemeData(notes[j].phoneme);
                    if (n.kind == PhonemeKind::PAUSE) { break; }
                    if (vowelLike(n.kind)) { right = &aims[j]; }
                }
                if (!left) { left = right ? right : &restAim; }
                if (!right) { right = left; }
                const bool sonorant = d.kind == PhonemeKind::NASAL || d.kind == PhonemeKind::LIQUID;
                // 울림소리 사이의 튕김은 스치듯 짧아 입이 다 닫히지 않음
                const bool tap = notes[i].phoneme == Phoneme::R && !voiceless(before);
                // ㅇ 은 홀소리와 만나는 자리가 ㄱ 과 같음(여린입천장). 울리는 동안의 공명만 제 것
                const bool velarNasal = notes[i].phoneme == Phoneme::NG;
                const PhonemeData& place = velarNasal ? phonemeData(Phoneme::K) : d;
                for (int k = 0; k < 3; ++k) {
                    // 첫째 공명은 닫힌 자리 가까이에서 시작해 40 ms 안팎에 열림(녹음에서 잰 값)
                    const float pull = k == 0 ? (tap ? 0.60f : (d.kind == PhonemeKind::NASAL ? 0.70f : (notes[i].phoneme == Phoneme::R ? 0.0f : 0.30f))) : (velarNasal ? (left->formant[1] > 900.0f ? 0.80f : 0.95f) : (place.formant[1] < 1000.0f && right->formant[1] > 1600.0f ? 0.45f : place.coarticulation));
                    // 콧소리의 첫째 공명(480)은 콧길의 것이라 입길의 경계는 닫힌 입(250)에서 시작
                    const float locus = velarNasal && k == 0 ? 0.95f * left->formant[0] : d.kind == PhonemeKind::NASAL && k == 0 ? 250.0f : place.formant[k];
                    float from = (velarNasal && k == 0 ? locus : locus + pull * (left->formant[k] - locus)) * formantScale;
                    // 홀소리에서 ㄴ 으로 닿을 때는 둘째 공명이 1400~1500 까지 오름(녹음의 「란」·「안」). 덜 오르면 「건」이 「겁」, 「문」이 「목」처럼 들림
                    if (notes[i].phoneme == Phoneme::N && k == 1 && vowelLike(before.kind) && left->formant[1] < 1800.0f) { from = (1800.0f + 0.4f * (left->formant[1] - 1800.0f)) * formantScale; }
                    const float closed = velarNasal && k == 0 ? 250.0f : locus;
                    const float to = (closed + (velarNasal && k > 0 ? 0.92f : pull) * (right->formant[k] - closed)) * formantScale;
                    // ㅇ 은 혀 뒤만 닿아 콧소리로 넘어가도 앞 홀소리의 첫째 공명이 남아 천천히 내려감. 빨리 떨어지면 ㄹ·ㄴ 받침처럼 들림
                    const float linger = velarNasal && k == 0 ? (left->formant[0] < d.formant[0] ? 0.3f : 0.75f) : 0.0f;
                    float head = (d.formant[k] + linger * (left->formant[k] - d.formant[k])) * formantScale;
                    float tail = (d.formant[k] + (after.kind == PhonemeKind::PAUSE ? 0.0f : 0.6f * linger) * (left->formant[k] - d.formant[k])) * formantScale;
                    const bool passing = velarNasal && vowelLike(after.kind);
                    if (passing) {
                        // 홀소리 사이의 ㅇ: 첫째 공명이 440 안팎으로 내려가고 둘째·셋째는 다음 홀소리로 그대로 이어짐. 제자리에 버티면 「방이」가 「발이」처럼 들림
                        if (k == 0) { head = tail = (300.0f + 0.32f * maxOf(left->formant[0] - 300.0f, 0.0f)) * formantScale; }
                        else {
                            head = tail = (left->formant[k] + 0.9f * (right->formant[k] - left->formant[k])) * formantScale;
                            // 여린입천장 소리의 표지: 둘째와 셋째 공명이 모임. 벌어져 있으면 ㄴ 처럼 들림
                            if (k == 2 && right->formant[1] > 1500.0f) { head = tail = (0.9f * right->formant[1] + 0.1f * left->formant[1] + 330.0f) * formantScale; }
                            from = (left->formant[k] + 0.1f * (right->formant[k] - left->formant[k])) * formantScale;
                        }
                    }
                    // 닿소리 앞의 ㅇ: 첫째 공명이 금방 내려감. 말끝처럼 남으면 「방금」이 「발금」처럼 들림
                    const bool closing = velarNasal && !passing && after.kind != PhonemeKind::PAUSE;
                    // ㅇ 은 혀끝이 놀아 둘째 공명이 앞 홀소리에 머물고(앞홀소리면 더 오름) 셋째가 그리로 모임. ㄴ 은 어느 홀소리에서든 1400~1700 으로 감 — 둘을 가르는 표지
                    if (velarNasal && k > 0) {
                        const float back = left->formant[1];
                        const float second = back < 1600.0f ? (back < 1000.0f ? maxOf(0.84f * back, 580.0f) : minOf(0.97f * back, 1150.0f)) : back + 0.35f * (2400.0f - back);
                        const float third = back < 1600.0f ? minOf(1620.0f + 0.8f * second, 2500.0f) : second + 320.0f;
                        const float mine = (k == 1 ? second : third) * formantScale;
                        if (!passing) { from = head = tail = mine; }
                        else if (k == 2) { from = mine; }
                    }
                    // 말끝: ㅏ 처럼 크게 벌린 홀소리만 첫째 공명이 오래 남음. 그 밖에서도 남기면 홀소리가 길어진 것 같아 「성」이 「서」처럼 들림
                    const bool narrowEnd = velarNasal && after.kind == PhonemeKind::PAUSE && left->formant[0] < 650.0f;
                    if (narrowEnd && k == 0) { head = (d.formant[0] + 0.3f * (left->formant[0] - d.formant[0])) * formantScale; tail = 440.0f * formantScale; }
                    if (closing && k == 0) {
                        head = (d.formant[0] + 0.5f * (left->formant[0] - d.formant[0])) * formantScale;
                        tail = 460.0f * formantScale;
                    }
                    if (sonorant) {
                        // ㅇ 은 천천히 넘어감. 빨리 닫으면 코가 막힌 듯 먹먹하게 들림
                        const float glide = passing ? 10.0f : closing || narrowEnd ? 20.0f : velarNasal ? minOf(42.0f, 0.47f * (s.end - s.start)) : d.kind == PhonemeKind::NASAL || notes[i].phoneme == Phoneme::R ? 3.0f : 12.0f;
                        // 낱말 속의 ㅇ 은 끝까지 버티다 떨어짐. 양쪽 다 천천히면 버티는 데가 없어 스치는 ㄹ 처럼 들림
                        const float leaveGlide = velarNasal && after.kind != PhonemeKind::PAUSE ? 8.0f : glide;
                        const bool own = (k == 0 && !tap) || velarNasal || notes[i].phoneme == Phoneme::L;
                        // 겹친 소리 사이에서는 홀소리 쪽으로 다녀오지 않음
                        if (i == 0 || notes[i - 1].phoneme != notes[i].phoneme) {
                            addKey(Channel(F1 + k), s.start - glide, from, Ease::IN);
                            addKey(Channel(F1 + k), s.start + glide, own ? head : from);
                        }
                        if (i + 1 >= count || notes[i + 1].phoneme != notes[i].phoneme) {
                            addKey(Channel(F1 + k), s.end - leaveGlide, own ? tail : to);
                            addKey(Channel(F1 + k), s.end + leaveGlide, passing ? (k == 0 ? tail : right->formant[k] * formantScale) : to);
                        }
                    }
                    else {
                        addKey(Channel(F1 + k), s.start, from, Ease::IN);
                        // 터질 때와 숨 속의 공명. 둥근 홀소리 앞의 ㄱ 은 그 홀소리의 둘째 공명 한 점에 몰리고(녹음의 「공」·「구」 500~800 Hz),
                        // ㅣ 앞에서는 ㄱ·ㅋ 이 셋째(2.7 kHz), ㅍ 이 둘째(1.9 kHz) 공명에 몰림. 바뀌면 「필」이 「길」처럼 들림
                        const Phoneme self = notes[i].phoneme;
                        const Phoneme next = i + 1 < count ? notes[i + 1].phoneme : Phoneme::PAUSE;
                        const bool velar = self == Phoneme::K || self == Phoneme::KK || self == Phoneme::KH;
                        const bool frontal = next == Phoneme::I || next == Phoneme::J;
                        float burst = to;
                        if (velar && rounded(next) && k < 2) { burst = (k == 0 ? 0.9f : 1.0f) * right->formant[k] * formantScale; }
                        else if (velar && frontal && k > 0) { burst = (k == 1 ? 2450.0f : 2950.0f) * formantScale; }
                        else if (place.formant[1] < 1000.0f && frontal && k > 0) { burst = (k == 1 ? 1900.0f : 2450.0f) * formantScale; }
                        else if (next == Phoneme::J && k == 1) { burst = 2050.0f * formantScale; }
                        addKey(Channel(F1 + k), s.release, burst);
                    }
                    // 앞홀소리에서는 모인 둘째·셋째가 너무 울려 ㄹ 처럼 들리므로 폭을 넓힘(녹음에서 2~2.6 kHz 가 30 dB 아래)
                    const float width = (velarNasal && !passing && k > 0 && left->formant[1] >= 1600.0f ? 2.6f : 1.0f) * d.bandwidth[k];
                    addKey(Channel(B1 + k), s.start + (passing ? 10.0f : closing || narrowEnd ? 20.0f : velarNasal ? minOf(50.0f, 0.56f * (s.end - s.start)) : 4.0f), width);
                    addKey(Channel(B1 + k), s.end - 2.0f, width);
                }
                // ---- 갈이·터짐
                // 봉우리의 주파수가 0 인 터짐은 여기서 내지 않고 숨처럼 입길을 지나게 함(아래)
                if (s.noiseEnd > s.release || d.kind == PhonemeKind::FRICATIVE) {
                    const float begin = d.kind == PhonemeKind::FRICATIVE ? s.start : s.release;
                    const float length = s.noiseEnd - begin;
                    for (int n = 0; n < 2; ++n) {
                        if (d.noise[n].level <= 0.0f || d.noise[n].hz <= 0.0f) { continue; }
                        const Channel level = n == 0 ? NOISE1 : NOISE2;
                        // ㅅ 은 둥근 홀소리 앞에서 낮은 쪽(3.8 kHz)에 몰리고, 그 밖에서는 높은 쪽이 셈. 늘 낮으면 ㅈ, 늘 퍼지면 ㅎ 처럼 들림
                        detail::NoiseBand band = d.noise[n];
                        const bool round = i + 1 < count && rounded(notes[i + 1].phoneme);
                        // ㄱ 은 다음 홀소리의 둘째 공명 가까운 좁은 데서 터짐(녹음의 「고」 500~900, 「각」 900~2000). 넓게 퍼지면 ㅂ 처럼 들림
                        if (notes[i].phoneme == Phoneme::K && round) { band.level = 0.0f; }
                        else if (notes[i].phoneme == Phoneme::K && i + 1 < count && notes[i + 1].phoneme == Phoneme::EO) { band.level = 0.0f; }
                        else if (notes[i].phoneme == Phoneme::K && i + 1 < count && notes[i + 1].phoneme == Phoneme::A) { band = { 1500.0f, 450.0f, 0.010f }; }
                        // ㅍ 은 높은 잡음보다 입길을 지난 숨이 주됨
                        if (notes[i].phoneme == Phoneme::PH) { band.level *= 0.45f; }
                        if (notes[i].phoneme == Phoneme::T) { band.level *= 0.5f; }
                        if (notes[i].phoneme == Phoneme::P && round) { band = { 1200.0f, 1800.0f, 0.010f }; }
                        if (notes[i].phoneme == Phoneme::S && round) {
                            if (n == 0) { band = { 3900.0f, 900.0f, 0.018f }; }
                            else { band.level *= 0.6f; }
                        }
                        stepKey(n == 0 ? NOISE1_HZ : NOISE2_HZ, begin, band.hz * formantScale);
                        stepKey(n == 0 ? NOISE1_WIDTH : NOISE2_WIDTH, begin, band.width);
                        addKey(level, begin, 0.0f);
                        if (d.kind == PhonemeKind::FRICATIVE) {
                            addKey(level, begin + 0.35f * length, 0.85f * band.level);
                            addKey(level, begin + 0.80f * length, band.level);
                        }
                        else {
                            addKey(level, begin + 1.0f, band.level);
                            // 긴 갈이(ㅈ 무리)는 버티다 줄고, 짧은 터짐은 바로 줄어듦
                            addKey(level, begin + (length > 25.0f ? 0.65f : 0.25f) * length, 0.9f * band.level);
                        }
                        if (d.breathMS > 0.0f && d.noise[0].hz > 0.0f) {
                            // 뒤따르는 숨에도 높은 소리가 남음 — 바로 끊기면 터지는 소리가 따로 떨어져 들림
                            // ㅌ 에서는 조금만 — 길게 끌리면 「통」이 「충」처럼 들림
                            const float lasting = notes[i].phoneme == Phoneme::TH || notes[i].phoneme == Phoneme::P ? 0.45f : 1.0f;
                            addKey(level, s.noiseEnd + 4.0f, 0.5f * lasting * band.level);
                            addKey(level, s.end, 0.4f * lasting * band.level);
                            addKey(level, s.end + 25.0f, 0.0f);
                        }
                        else { addKey(level, s.noiseEnd + 4.0f, 0.0f); }
                    }
                }
            }
            else {
                // ㅎ: 다음 홀소리의 입 모양으로 내는 숨. 공명은 이웃 홀소리의 꺾은점이 만들고 폭만 넓힘
                for (int k = 0; k < 3; ++k) {
                    addKey(Channel(B1 + k), s.start + 10.0f, d.bandwidth[k]);
                    addKey(Channel(B1 + k), s.end, d.bandwidth[k]);
                }
            }

            // ---- 숨
            // ㄱ 무리의 터짐: 입 안쪽에서 터져 앞쪽 입길의 공명을 다 지남. 띠 잡음으로 내면 높은 소리가 새어 센입천장 갈이(ㄷ·ㅌ)처럼 들림
            // ㄷ·ㅌ 도 낮은 쪽(250~800 Hz)이 함께 터짐 — 없으면 「통」이 「쏭」처럼 들림
            const Phoneme self = notes[i].phoneme;
            const Phoneme next = i + 1 < count ? notes[i + 1].phoneme : Phoneme::PAUSE;
            const bool dental = self == Phoneme::T || self == Phoneme::TH;
            const bool tractBurst = d.kind == PhonemeKind::STOP && d.noise[0].level > 0.0f && (d.noise[0].hz <= 0.0f || dental);
            // 뒤쪽 홀소리 앞의 ㄱ·ㅋ 은 숨이 세고 500~1200 Hz 에 몰림(녹음의 「공」·「겅」). 여리면 「봉」처럼 들림
            const bool back = rounded(next) || next == Phoneme::EO;
            const float breathLevel = d.breath * (self == Phoneme::K ? (back ? 2.8f : 1.2f) : self == Phoneme::KH ? (back ? 1.8f : 1.0f) : self == Phoneme::TH ? (back ? 2.4f : 1.6f) : self == Phoneme::PH ? 1.9f : self == Phoneme::T ? 1.25f : 1.0f);
            if (tractBurst) {
                const float level = dental ? 0.8f : (self == Phoneme::K && next == Phoneme::A ? 0.6f : self == Phoneme::K && rounded(next) ? 2.4f : next == Phoneme::I || next == Phoneme::J ? 0.6f : 1.0f) * d.noise[0].level;
                addKey(BREATH, s.release, 0.0f);
                addKey(BREATH, s.release + 1.5f, level);
                addKey(BREATH, s.noiseEnd, 0.6f * level);
                addKey(BREATH, s.noiseEnd + 5.0f, d.breathMS > 0.0f ? breathLevel : 0.0f);
            }
            if (s.end > s.noiseEnd && d.breathMS > 0.0f) {
                const float level = breathLevel;
                // 갈이와 숨, 숨과 성대 소리를 겹쳐 한 덩어리로 들리게 함(차례로 끊어 내면 소리가 따로 놂)
                if (!tractBurst) {
                    addKey(BREATH, d.kind == PhonemeKind::STOP ? s.release : s.noiseEnd - 25.0f, 0.0f);
                    addKey(BREATH, s.noiseEnd, level);
                }
                addKey(BREATH, s.end, 0.8f * level);
                addKey(BREATH, s.end + 45.0f, 0.0f);
            }

            // ---- 콧길
            // ㅁ 은 낮은 첫째 공명만으로 충분하고 영점을 더하면 「음」이 따로 떨어져 들림. ㅇ 은 첫째 공명을 남기고 1 kHz 언저리에 골을 팜. ㄴ 은 영점이 없으면 ㄹ 처럼 들림.
            // 떼는 순간 바로 닫음 — 홀소리까지 끌면 낮은 울림이 겹쳐 둘로 갈려 들림
            if (notes[i].phoneme == Phoneme::NG) {
                // 극과 영점을 겹친 채(서로 지워짐) 옮긴 뒤 극의 폭만 넓혀 그 자리에 골을 팜
                const float dip = NG_DIP_HZ * formantScale;
                const bool openNG = i > 0 && notes[i - 1].phoneme == Phoneme::A;
                const float lead = after.kind != PhonemeKind::PAUSE ? 25.0f : 70.0f;
                addKey(NASAL_ZERO, s.start - lead - 8.0f, NASAL_POLE_HZ);
                addKey(NASAL_POLE, s.start - lead - 8.0f, NASAL_POLE_HZ);
                addKey(NASAL_ZERO, s.start - lead, dip);
                addKey(NASAL_POLE, s.start - lead, dip);
                addKey(NASAL_POLE_WIDTH, s.start - lead, NASAL_WIDTH);
                addKey(NASAL_POLE_WIDTH, s.start + (after.kind != PhonemeKind::PAUSE ? 12.0f : minOf(openNG ? 60.0f : 25.0f, 0.67f * (s.end - s.start))), NG_DIP_WIDTH);
                addKey(NASAL_POLE_WIDTH, s.end - 8.0f, NG_DIP_WIDTH);
                addKey(NASAL_POLE_WIDTH, s.end + 8.0f, NASAL_WIDTH);
                addKey(NASAL_ZERO, s.end + 8.0f, dip);
                addKey(NASAL_POLE, s.end + 8.0f, dip);
                addKey(NASAL_ZERO, s.end + 14.0f, NASAL_POLE_HZ);
                addKey(NASAL_POLE, s.end + 14.0f, NASAL_POLE_HZ);
            }
            if (notes[i].phoneme == Phoneme::N) {
                const bool sameBefore = i > 0 && notes[i - 1].phoneme == notes[i].phoneme;
                const bool sameAfter = i + 1 < count && notes[i + 1].phoneme == notes[i].phoneme;
                if (!sameBefore) {
                    addKey(NASAL_ZERO, s.start - 40.0f, NASAL_POLE_HZ);
                    addKey(NASAL_ZERO, s.start + 4.0f, NASAL_MURMUR_ZERO_HZ);
                }
                if (!sameAfter) {
                    addKey(NASAL_ZERO, s.end - 5.0f, NASAL_MURMUR_ZERO_HZ);
                    addKey(NASAL_ZERO, s.end + 2.0f, NASAL_POLE_HZ);
                }
            }

            // ---- 성대
            // 음절마다 세기가 둥글게 부풀었다 잦아들고, 울리는 이웃과는 넓게 겹쳐 이어짐. 네모나게 켜고 끄면 글자마다 끊겨 들림
            if (!voiceless(d)) {
                const float length = s.end - s.start;
                const bool vowel = d.kind == PhonemeKind::VOWEL;
                // 낱말 속의 ㅁ·ㄴ 은 말머리보다 셈(녹음에서 홀소리보다 6~8 dB 아래). 여리면 울리는 ㄱ·ㅂ 처럼 들림
                const bool innerNasal = (notes[i].phoneme == Phoneme::M || notes[i].phoneme == Phoneme::N) && !voiceless(before) && after.kind != PhonemeKind::PAUSE;
                // 튕기는 ㄹ 은 혀가 닿는 동안 소리가 15 dB 쯤 꺼짐(녹음의 「아래」·「리」). 꺼지지 않으면 ㄹ 이 없는 듯 들림
                const float voicing = notes[i].phoneme == Phoneme::R ? (voiceless(before) ? 0.45f : 0.42f) * d.voicing : (innerNasal ? 1.4f : notes[i].phoneme == Phoneme::M ? 0.85f : (notes[i].phoneme == Phoneme::NG && !vowelLike(after.kind) && after.kind != PhonemeKind::PAUSE ? 1.2f : 1.0f)) * d.voicing;
                const float leave = vowel && !vowelLike(after.kind) ? 0.75f : 1.0f;
                if (voiceless(before)) {
                    // 숨·갈이가 다 끝나기 전에 울리기 시작함(사이가 비면 앞 소리가 따로 떨어짐)
                    const bool rest0 = before.kind == PhonemeKind::PAUSE;
                    const bool breathy = !rest0 && before.onsetOpen > OPEN_NEUTRAL;
                    const float begin = rest0 ? s.start : s.start - (breathy ? 8.0f : 5.0f);
                    const float ramp = rest0 ? minOf(30.0f, 0.4f * length) : 8.0f;
                    addKey(VOICING, begin, 0.0f);
                    addKey(VOICING, begin + ramp, voicing);
                    if (!rest0 && vowel) { addKey(VOICING, begin + 40.0f, 1.12f * voicing); }
                    stepKey(OPEN, begin, rest0 ? d.onsetOpen : before.onsetOpen);
                    stepKey(PITCH_ONSET, begin, rest0 ? 0.0f : before.onsetPitch);
                }
                else {
                    // ㅁ·ㄴ·ㄹ 을 떼는 순간이 음절에서 가장 세고 홀소리 동안 줄어듦(녹음에서 잰 꼴). 평평하게 버티면 홀소리가 첫소리와 따로 들림
                    const float burst = vowel && !vowelLike(before.kind) && notes[i - 1].phoneme != Phoneme::NG ? 1.25f : 1.0f;
                    addKey(VOICING, s.start + minOf(edgeMS(before, d), 0.4f * length), (burst > 1.0f ? 0.85f * burst : 1.0f) * voicing);
                    if (burst > 1.0f) {
                        addKey(VOICING, s.start + minOf(22.0f, 0.25f * length), burst * voicing);
                        addKey(VOICING, s.start + minOf(38.0f, 0.38f * length), burst * voicing);
                    }
                }
                if (after.kind == PhonemeKind::PAUSE) {
                    const float fade = minOf(vowel ? 150.0f : 110.0f, 0.85f * length);
                    addKey(VOICING, s.end - fade, voicing);
                    addKey(VOICING, s.end - 0.66f * fade, 0.75f * voicing);
                    addKey(VOICING, s.end - 0.35f * fade, 0.38f * voicing);
                    addKey(VOICING, s.end, 0.0f);
                }
                else {
                    if (vowel) {
                        addKey(VOICING, s.start + 0.55f * length, voicing);
                    }
                    if (voiceless(after)) {
                        addKey(VOICING, s.end - 12.0f, leave * voicing);
                        addKey(VOICING, s.end + 4.0f, 0.0f);
                    }
                    else {
                        addKey(VOICING, s.end - minOf(edgeMS(d, after), 0.4f * length), leave * voicing);
                    }
                }
                // 첫머리의 열림(된소리는 조인 소리, 예사·거센소리는 숨 섞인 소리)이 풀리는 시간
                // 콧소리·ㄹ 은 입이 막힌 동안 높은 소리가 없다가 떼는 순간 확 밝아짐(녹음에서 10~15 ms). 천천히 밝아지면 앞 울림과 홀소리가 갈려 들림
                // 받침 콧소리는 홀소리 때부터 콧길이 열려 첫소리만큼 어둡지 않음
                const float tilt = notes[i].phoneme == Phoneme::NG && (after.kind != PhonemeKind::PAUSE || (i > 0 && notes[i - 1].phoneme != Phoneme::A)) ? 16.0f
                    : d.kind == PhonemeKind::NASAL && !voiceless(before) && (notes[i].phoneme == Phoneme::M || !vowelLike(after.kind)) ? minOf(d.tilt, 14.0f) : d.tilt;
                addKey(TILT, s.start + (vowel && (before.kind == PhonemeKind::NASAL || before.kind == PhonemeKind::LIQUID) ? 13.0f : 4.0f), maxOf(0.0f, tilt + (keys_[OPEN].back().value - OPEN_NEUTRAL) * 18.0f));
                addKey(TILT, minOf(s.start + 70.0f, s.end - 4.0f), tilt);
                addKey(TILT, s.end - 4.0f, tilt);
                addKey(OPEN, minOf(s.start + 70.0f, s.end), OPEN_NEUTRAL);
                addKey(PITCH_ONSET, s.start + 100.0f, 0.0f);
            }
            // 말끝의 받침(ㄴ·ㅁ·ㅇ·ㄹ)은 제 높이까지 이어서 내려감
            if ((d.kind == PhonemeKind::NASAL || d.kind == PhonemeKind::LIQUID) && after.kind == PhonemeKind::PAUSE) { addKey(PITCH, s.end, notes[i].pitch); }
            if (d.kind == PhonemeKind::VOWEL) {
                // 짧은 홀소리는 가운데 한 점만 지나 높이가 멈추지 않고 이어짐. 긴 홀소리(노래)는 그 높이에 머묾
                const float edge = minOf(60.0f, 0.5f * (s.end - s.start));
                addKey(PITCH, s.start + edge, notes[i].pitch, Ease::SMOOTH);
                addKey(PITCH, s.end - edge, notes[i].pitch);
            }
        }
        // 홀소리가 하나도 없는 열
        if (keys_[PITCH].empty()) { addKey(PITCH, 0, 0); }
        if (keys_[LOUDNESS].empty()) { addKey(LOUDNESS, 0, 0); }
        for (int k = 0; k < 3; ++k) {
            if (keys_[F1 + k].empty()) { addKey(Channel(F1 + k), 0, rest.formant[k] * formantScale); }
            if (keys_[B1 + k].empty()) { addKey(Channel(B1 + k), 0, rest.bandwidth[k]); }
        }

        // ---- 소리 내는 쪽을 처음으로
        for (Filter& f : cascade_) { f = Filter{}; }
        nasalPole_ = Filter{};
        nasalZero_ = Filter{};
        noiseBand_[0] = Filter{};
        noiseBand_[1] = Filter{};
        voiceNoise_ = Filter{};
        {
            const double width = 3000.0;
            setResonator(&voiceNoise_, clampOf(5000.0, 100.0, 0.45 * rate_), width);
            voiceNoise_.a = 0.5 * (1.0 + voiceNoise_.c) * sqrt(3.0 * rate_ / (PI * width));
        }
        // 넷째부터는 고정. 성도의 공명은 약 1 kHz 마다 끝없이 있으므로 레이트가 담는 데까지 둠(없으면 높은 쪽이 너무 어두움)
        cascadeCount_ = 3;
        while (cascadeCount_ < CASCADE_MAX) {
            const double hz = (3450.0 + 1000.0 * (cascadeCount_ - 3)) * formantScale;
            if (hz > 0.45 * rate_) { break; }
            setResonator(&cascade_[cascadeCount_], hz, 220.0 + 90.0 * (cascadeCount_ - 3));
            ++cascadeCount_;
        }
        position_ = 0;
        phase_ = phaseStep_ = tiltState_ = breathState_ = 0;
        noiseState_ = 0;
        noiseFactor_ = 1.0 - exp(-2.0 * PI * 7000.0 / rate_);
        breathFactor_ = 1.0 - exp(-2.0 * PI * 1500.0 / rate_);
        cycleStep_ = cycleLevel_ = 1;
        voicing_ = voicingStep_ = breath_ = breathStep_ = 0;
        noise_[0] = noise_[1] = noiseStep_[0] = noiseStep_[1] = 0;
        cycle_ = 0;
        const Rng root(profile.seed);
        breathRng_ = root.split(1);
        noiseRng_ = root.split(2);
        cycleRng_ = root.split(3);
        Rng flutter = root.split(4);
        for (double& p : flutterPhase_) { p = 2.0 * PI * flutter.nextDouble01(); }
    }

    void SpeechSynth::tick() {
        const float ms = float(double(position_) * 1000.0 / rate_);
        for (uint32_t c = 0; c < CHANNEL_COUNT; ++c) {
            const Array<Key>& keys = keys_[c];
            uint32_t& at = cursor_[c];
            while (at + 1 < keys.size() && keys[at + 1].ms <= ms) { ++at; }
            const Key& a = keys[at];
            value_[c] = a.value;
            if (at + 1 < keys.size() && ms > a.ms) {
                const Key& b = keys[at + 1];
                float t = (ms - a.ms) / (b.ms - a.ms);
                if (b.ease == Ease::SMOOTH) { t = t * t * (3.0f - 2.0f * t); }
                else if (b.ease == Ease::OUT) { t = t * (2.0f - t); }
                else if (b.ease == Ease::IN) { t = t * t; }
                value_[c] = a.value + (b.value - a.value) * t;
            }
        }

        const double nyquist = 0.45 * rate_;
        for (int k = 0; k < 3; ++k) { setResonator(&cascade_[k], clampOf(value_[F1 + k], 100.0, nyquist), maxOf(value_[B1 + k], 30.0f)); }
        setResonator(&nasalPole_, value_[NASAL_POLE], value_[NASAL_POLE_WIDTH]);
        // 영점 = 공명 필터의 거꾸로
        Filter zero;
        setResonator(&zero, value_[NASAL_ZERO], NASAL_WIDTH);
        nasalZero_.a = 1.0 / zero.a;
        nasalZero_.b = -zero.b / zero.a;
        nasalZero_.c = -zero.c / zero.a;

        // 나란한 띠 필터. 흰 잡음(고름, 분산 1/3)이 지난 뒤의 실효값이 폭·레이트와 무관하게 1 이 되도록 맞춤
        const double gain = pow(10.0, value_[LOUDNESS] / 20.0);
        for (int n = 0; n < 2; ++n) {
            const double width = value_[n == 0 ? NOISE1_WIDTH : NOISE2_WIDTH];
            setResonator(&noiseBand_[n], clampOf(value_[n == 0 ? NOISE1_HZ : NOISE2_HZ], 100.0, nyquist), width);
            const double r2 = -noiseBand_[n].c;
            noiseBand_[n].a = 0.5 * (1.0 - r2) * sqrt(3.0 * rate_ / (PI * width));
            noiseStep_[n] = (value_[n == 0 ? NOISE1 : NOISE2] * gain - noise_[n]) / tickFrames_;
        }

        // 성대가 다시 울리기 시작하면 주기의 처음부터
        if (voicing_ < 1e-9 && value_[VOICING] > 0.0f) { phase_ = 0; }
        voicingStep_ = (value_[VOICING] * gain - voicing_) / tickFrames_;
        // 목소리의 숨은 성대가 울리는 만큼만 섞임
        const double breath = value_[BREATH] + 0.4 * clampOf(profile_.breath, 0.0, 1.0) * value_[VOICING];
        // 입이 막혀 어두운 동안에는 높은 숨소리도 안 나옴
        voiceNoiseLevel_ = VOICE_NOISE_GAIN * pow(10.0, -0.1 * maxOf(value_[TILT] - 11.0f, 0.0f)) * (0.6 + 4.0 * clampOf(profile_.breath, 0.0, 1.0));
        breathStep_ = (breath * gain * BREATH_GAIN * sqrt(3.0 * rate_ / 48000.0) - breath_) / tickFrames_;

        // 높이: 정한 값 + 첫머리의 차 + 늘 있는 작은 흔들림(느린 사인 셋) + 떨림
        const double sec = ms * 0.001;
        double semitones = value_[PITCH] * profile_.pitchRange + value_[PITCH_ONSET];
        semitones += 0.10 * (sin(2.0 * PI * 1.7 * sec + flutterPhase_[0]) + sin(2.0 * PI * 3.1 * sec + flutterPhase_[1]) + sin(2.0 * PI * 5.3 * sec + flutterPhase_[2]));
        semitones += 0.8 * clampOf(profile_.tremor, 0.0, 1.0) * sin(2.0 * PI * 5.5 * sec);
        const double hz = clampOf(profile_.pitchHz * pow(2.0, semitones / 12.0), 20.0, 0.1 * rate_);
        phaseStep_ = hz / rate_;
        open_ = clampOf(value_[OPEN] + 0.15 * (clampOf(profile_.breath, 0.0, 1.0) - 0.1), 0.25, 0.85);

        const double tilt = maxOf(value_[TILT], 0.3f);
        const double cut = 3000.0 / sqrt(pow(10.0, tilt / 10.0) - 1.0);
        tiltFactor_ = 1.0 - exp(-2.0 * PI * cut / rate_);

        // 무음 뒤에 남은 아주 작은 상태가 비정규 수로 내려가 느려지지 않게 지움
        for (uint32_t i = 0; i < cascadeCount_ + 4; ++i) {
            Filter& f = i < cascadeCount_ ? cascade_[i] : (i == cascadeCount_ ? nasalPole_ : (i == cascadeCount_ + 1 ? nasalZero_ : noiseBand_[i - cascadeCount_ - 2]));
            if (fabs(f.s1) < 1e-20 && fabs(f.s2) < 1e-20) { f.s1 = f.s2 = 0; }
        }
        if (fabs(tiltState_) < 1e-20) { tiltState_ = 0; }
        if (fabs(breathState_) < 1e-20) { breathState_ = 0; }
        if (fabs(noiseState_) < 1e-20) { noiseState_ = 0; }
    }

    uint32_t SpeechSynth::render(float* out, uint32_t frames) {
        uint32_t written = 0;
        for (; written < frames && position_ < length_; ++written, ++position_) {
            if (position_ % tickFrames_ == 0) { tick(); }
            voicing_ += voicingStep_;
            breath_ += breathStep_;

            // ---- 성대 소리: 성대 흐름 u = x² − x³ (x = 열린 동안의 자리 0~1)의 기울기. 닫힐 때의 꺾임이 배음을 만듦
            const double step = phaseStep_ * cycleStep_;
            double source = 0.0;
            if (phase_ < open_) {
                const double x = phase_ / open_;
                source = 2.0 * x - 3.0 * x * x;
            }
            // 닫히는 순간의 뜀(−1 → 0)을 앞뒤 한 샘플에 걸쳐 둥글려 배음이 접히지 않게 함
            const double edge = (phase_ - open_) / step;
            if (edge >= -1.0 && edge < 0.0) { source += 0.5 * (edge + 1.0) * (edge + 1.0); }
            else if (edge >= 0.0 && edge < 1.0) { source -= 0.5 * (1.0 - edge) * (1.0 - edge); }
            source *= voicing_ > 0.0 ? voicing_ * cycleLevel_ : 0.0;
            tiltState_ += tiltFactor_ * (source - tiltState_);

            // 숨: 성대가 울리는 동안은 열린 때에만 셈
            double breath = (2.0 * breathRng_.nextDouble01() - 1.0) * breath_;
            if (voicing_ > 0.1 && phase_ >= open_) { breath *= 0.4; }

            phase_ += step;
            if (phase_ >= 1.0) {
                phase_ -= 1.0;
                ++cycle_;
                // 주기마다의 흔들림. 거칢이 크면 한 주기 걸러 약해지는 꼴(쉰 소리)도 섞임
                const double rough = clampOf(profile_.roughness, 0.0, 1.0);
                const double r1 = 2.0 * cycleRng_.nextDouble01() - 1.0, r2 = 2.0 * cycleRng_.nextDouble01() - 1.0;
                cycleStep_ = 1.0 + r1 * (0.005 + 0.06 * rough);
                cycleLevel_ = 1.0 + r2 * (0.03 + 0.25 * rough) - (cycle_ & 1 ? 0.35 * rough : 0.0);
            }

            // 숨은 높은 쪽이 여림(그대로 두면 ㄷ 뒤의 숨이 ㅈ 의 갈이처럼 들림)
            breathState_ += breathFactor_ * (breath - breathState_);

            // ---- 줄지은 공명: 콧길의 영점·극, 높은 공명에서 낮은 공명으로
            double v = tiltState_ + breathState_;
            {
                const double y = nasalZero_.a * v + nasalZero_.b * nasalZero_.s1 + nasalZero_.c * nasalZero_.s2;
                nasalZero_.s2 = nasalZero_.s1;
                nasalZero_.s1 = v;
                v = nasalPole_.a * y + nasalPole_.b * nasalPole_.s1 + nasalPole_.c * nasalPole_.s2;
                nasalPole_.s2 = nasalPole_.s1;
                nasalPole_.s1 = v;
            }
            for (uint32_t i = cascadeCount_; i-- > 0;) {
                Filter& f = cascade_[i];
                v = f.a * v + f.b * f.s1 + f.c * f.s2;
                f.s2 = f.s1;
                f.s1 = v;
            }

            // ---- 나란한 갈이 잡음
            const double white = 2.0 * noiseRng_.nextDouble01() - 1.0;
            double noise = 0.0;
            for (int n = 0; n < 2; ++n) {
                noise_[n] += noiseStep_[n];
                Filter& f = noiseBand_[n];
                // 입력의 두 샘플 차(0 Hz 를 막는 띠 꼴)는 상태를 옮긴 꼴로 — 상태 둘로 충분
                const double y = f.a * white + f.s1;
                f.s1 = f.b * y + f.s2;
                f.s2 = f.c * y - f.a * white;
                noise += y * noise_[n];
            }

            {
                // 성대가 열린 때에 셈
                const double open = phase_ < open_ ? 1.0 : 0.5;
                const double y = voiceNoise_.a * white + voiceNoise_.s1;
                voiceNoise_.s1 = voiceNoise_.b * y + voiceNoise_.s2;
                voiceNoise_.s2 = voiceNoise_.c * y - voiceNoise_.a * white;
                noise += y * open * voiceNoiseLevel_ * (voicing_ > 0.0 ? voicing_ : 0.0);
            }

            // 9 kHz 위가 남으면 ㅅ·ㅍ 이 ㅎ 의 바람 소리처럼 들림
            noiseState_ += noiseFactor_ * (noise - noiseState_);
            double sample = OUTPUT_GAIN * v + noiseState_;
            const double size = fabs(sample);
            if (size > 0.8) {
                const double soft = 0.8 + 0.2 * tanh((size - 0.8) / 0.2);
                sample = sample < 0.0 ? -soft : soft;
            }
            out[written] = float(sample);
        }
        for (uint32_t i = written; i < frames; ++i) { out[i] = 0.0f; }
        return written;
    }
}
