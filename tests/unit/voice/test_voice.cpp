// 목소리 합성(spec-67 VW1) CPU 단위 시험.
//   test_voice           IPA 읽기(왕복·가장 긴 표기·오류 자리), 끊어 부르기 = 한 번에 부르기(비트까지), 다시 시작, 시드,
//                        NaN·범위(음소 전부 × 설정의 양 끝, 음소 짝 전부, 엉뚱한 값), 길이·빈 열, 홀소리의 공명, 높이
// 소리가 좋은지, 알아들을 만한지는 재지 않습니다(귀로 봄 — tools/yr_voicesample).

#include "yr_speech_synth.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

using yr::Array;
using yr::Phoneme;
using yr::PhonemeNote;
using yr::SpeechSynth;
using yr::VocalProfile;

static long g_checks = 0;
static long g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

static constexpr int PHONEMES = int(Phoneme::COUNT);
static constexpr double PI = 3.14159265358979323846;

static PhonemeNote note(Phoneme p, float ms = 0.0f, float pitch = 0.0f) {
    PhonemeNote n;
    n.phoneme = p;
    n.durationMS = ms;
    n.pitch = pitch;
    return n;
}

/// 한 번에 다 낸 소리.
static void say(SpeechSynth* synth, const Array<PhonemeNote>& notes, const VocalProfile& profile, Array<float>* out) {
    synth->start(notes.data(), uint32_t(notes.size()), profile);
    out->clear();
    out->resize(size_t(synth->length()));
    CHECK(synth->render(out->data(), uint32_t(out->size())) == out->size());
    CHECK(synth->done());
}

static bool same(const Array<float>& a, const Array<float>& b) {
    return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}

/// 유한하고 −1~1 안인지. 소리가 하나도 없으면 *silent.
static bool sane(const Array<float>& pcm, bool* silent = nullptr) {
    if (silent) { *silent = true; }
    for (const float v : pcm) {
        if (!(v >= -1.0f && v <= 1.0f)) { return false; }
        if (silent && std::fabs(v) > 1e-3f) { *silent = false; }
    }
    return true;
}

static const char* SENTENCE = "annjʌŋhasejo | tʰoŋɾoɾɯl tɕʰadʑasʌ p͈alli katɕa";

// ---------------------------------------------------------------- IPA

static void testIpa() {
    Array<PhonemeNote> notes;
    char all[512] = "";
    for (int i = 0; i < PHONEMES; ++i) {
        const char* symbol = yr::phonemeSymbol(Phoneme(i));
        CHECK(symbol[0] != 0);
        notes.clear();
        CHECK(yr::parseIpa(symbol, &notes));
        CHECK(notes.size() == 1 && notes[0].phoneme == Phoneme(i));
        for (int j = 0; j < i; ++j) { CHECK(std::strcmp(symbol, yr::phonemeSymbol(Phoneme(j))) != 0); }
        std::strcat(all, symbol);
        std::strcat(all, i % 2 ? "." : " ");
    }
    CHECK(yr::phonemeSymbol(Phoneme::COUNT)[0] == 0);

    notes.clear();
    CHECK(yr::parseIpa(all, &notes));
    CHECK(notes.size() == size_t(PHONEMES));
    for (size_t i = 0; i < notes.size(); ++i) {
        CHECK(notes[i].phoneme == Phoneme(i));
        CHECK(notes[i].durationMS == 0.0f && notes[i].pitch == 0.0f && notes[i].loudness == 0.0f);
    }

    // 붙여 쓰면 가장 긴 표기
    notes.clear();
    CHECK(yr::parseIpa("tatʰatɕʰaga", &notes));
    const Phoneme expected[] = { Phoneme::T, Phoneme::A, Phoneme::TH, Phoneme::A, Phoneme::CH, Phoneme::A, Phoneme::G, Phoneme::A };
    CHECK(notes.size() == 8);
    for (size_t i = 0; i < 8 && i < notes.size(); ++i) { CHECK(notes[i].phoneme == expected[i]); }

    // 오류: 그 바이트 자리, 앞까지 읽은 것은 뒤에 붙어 남음
    size_t at = 99;
    CHECK(!yr::parseIpa("ʌa Xa", &notes, &at));
    CHECK(at == 4);
    CHECK(notes.size() == 10 && notes[8].phoneme == Phoneme::EO && notes[9].phoneme == Phoneme::A);
    CHECK(!yr::parseIpa("X", &notes));
    CHECK(!yr::parseIpa("a\xCA", &notes, &at) && at == 1);   // 잘린 UTF-8
    notes.clear();
    CHECK(yr::parseIpa("", &notes) && yr::parseIpa(" . ", &notes) && notes.empty());
}

// ---------------------------------------------------------------- 되풀이

static void testRepeat() {
    Array<PhonemeNote> notes;
    CHECK(yr::parseIpa(SENTENCE, &notes));
    for (size_t i = 0; i < notes.size(); ++i) { notes[i].pitch = float(i % 5) - 2.0f; }
    VocalProfile profile;
    profile.breath = 0.4f;
    profile.roughness = 0.5f;
    profile.tremor = 0.5f;
    profile.seed = 7;
    const uint32_t rates[] = { 8000, 44100, 48000 };
    for (const uint32_t rate : rates) {
        SpeechSynth synth(rate);
        Array<float> whole, pieces, again;
        say(&synth, notes, profile, &whole);
        bool silent = true;
        CHECK(sane(whole, &silent) && !silent);

        const uint32_t sizes[] = { 1, 7, 47, 480, 1021 };
        for (const uint32_t size : sizes) {
            pieces.clear();
            pieces.resize(whole.size());
            synth.start(notes.data(), uint32_t(notes.size()), profile);
            size_t at = 0;
            while (at < pieces.size()) {
                const uint32_t want = pieces.size() - at < size ? uint32_t(pieces.size() - at) : size;
                const uint32_t got = synth.render(pieces.data() + at, want);
                CHECK(got == want);
                if (!got) { break; }
                at += got;
                CHECK(synth.position() == at);
            }
            CHECK(synth.done());
            CHECK(same(whole, pieces));
        }

        // 말하던 중에 다시 시작해도 새로 만든 합성기와 같음
        for (uint32_t cut = 1; cut < 16; ++cut) {
            synth.start(notes.data(), uint32_t(notes.size()), profile);
            synth.render(pieces.data(), uint32_t(pieces.size() * cut / 16));
            CHECK(!synth.done());
            say(&synth, notes, profile, &again);
            CHECK(same(whole, again));
        }

        VocalProfile other = profile;
        other.seed = 8;
        say(&synth, notes, other, &again);
        CHECK(again.size() == whole.size() && !same(whole, again));
        // 거칢·떨림·숨이 없어도 시드는 소리를 가름
        VocalProfile plain, plainOther;
        plainOther.seed = 1;
        say(&synth, notes, plain, &whole);
        say(&synth, notes, plainOther, &again);
        CHECK(!same(whole, again));
    }
}

// ---------------------------------------------------------------- 범위

static void testRange() {
    Array<PhonemeNote> notes;
    Array<float> pcm;
    SpeechSynth low(8000);
    // 음소 전부 × 설정 일곱의 양 끝 모두
    for (int p = 0; p < PHONEMES; ++p) {
        notes.clear();
        notes.pushBack(note(Phoneme(p)));
        notes.pushBack(note(Phoneme::A, 0, 12));
        notes.pushBack(note(Phoneme(p), 0, -12));
        long bad = 0;
        for (uint32_t bits = 0; bits < 128; ++bits) {
            VocalProfile v;
            v.pitchHz = bits & 1 ? 500.0f : 50.0f;
            v.pitchRange = bits & 2 ? 2.0f : 0.0f;
            v.speed = bits & 4 ? 4.0f : 0.5f;
            v.tractLength = bits & 8 ? 1.4f : 0.6f;
            v.breath = bits & 16 ? 1.0f : 0.0f;
            v.roughness = bits & 32 ? 1.0f : 0.0f;
            v.tremor = bits & 64 ? 1.0f : 0.0f;
            say(&low, notes, v, &pcm);
            bool silent = true;
            if (!sane(pcm, &silent) || silent) { ++bad; }
        }
        if (bad) { std::printf("phoneme %s: %ld bad of 128\n", yr::phonemeSymbol(Phoneme(p)), bad); }
        CHECK(bad == 0);
    }
    // 레이트마다 음소 짝 전부(이웃에 따라 달라지는 규칙)
    const uint32_t rates[] = { 8000, 48000, 192000 };
    for (const uint32_t rate : rates) {
        SpeechSynth synth(rate);
        long bad = 0;
        for (int a = 0; a < PHONEMES; ++a) {
            if (rate == 192000 && a % 6) { continue; }
            for (int b = 0; b < PHONEMES; ++b) {
                notes.clear();
                notes.pushBack(note(Phoneme(a)));
                notes.pushBack(note(Phoneme(b)));
                notes.pushBack(note(Phoneme::I));
                say(&synth, notes, VocalProfile(), &pcm);
                if (!sane(pcm)) { ++bad; std::printf("%u Hz: %s %s\n", rate, yr::phonemeSymbol(Phoneme(a)), yr::phonemeSymbol(Phoneme(b))); }
            }
        }
        CHECK(bad == 0);
    }
    // 엉뚱한 값: 범위 밖 설정, 아주 짧은 길이, 큰 세기
    CHECK(yr::parseIpa(SENTENCE, &notes));
    for (int k = 0; k < 6; ++k) {
        VocalProfile v;
        if (k == 0) { v.pitchHz = 0.0f; }
        if (k == 1) { v.pitchHz = 1e6f; }
        if (k == 2) { v.tractLength = 0.0f; }
        if (k == 3) { v.tractLength = 50.0f; }
        if (k == 4) { v.breath = v.roughness = v.tremor = 100.0f; }
        if (k == 5) { v.breath = v.roughness = v.tremor = -100.0f; }
        for (size_t i = 0; i < notes.size(); ++i) {
            notes[i].durationMS = i % 3 ? 0.01f : 0.0f;
            notes[i].loudness = i % 2 ? 30.0f : -60.0f;
            notes[i].pitch = i % 2 ? 100.0f : -100.0f;
        }
        SpeechSynth synth(48000);
        say(&synth, notes, v, &pcm);
        CHECK(sane(pcm));
    }
}

// ---------------------------------------------------------------- 길이

static void testLength() {
    float buffer[64];
    SpeechSynth synth(48000);
    // 시작하지 않은 것, 빈 열
    for (int k = 0; k < 2; ++k) {
        for (float& v : buffer) { v = 9.0f; }
        CHECK(synth.done() && synth.length() == 0 && synth.position() == 0);
        CHECK(synth.render(buffer, 64) == 0);
        for (const float v : buffer) { CHECK(v == 0.0f); }
        synth.start(nullptr, 0, VocalProfile());
    }
    // 프레임 0 은 아무것도 바꾸지 않음
    const PhonemeNote a = note(Phoneme::A, 200.0f);
    synth.start(&a, 1, VocalProfile());
    CHECK(synth.render(nullptr, 0) == 0 && synth.position() == 0 && !synth.done());
    // 적은 길이는 그대로(빠르기를 타지 않음) + 끝의 여운, 안 적은 길이는 빠르기로 나눔
    CHECK(synth.length() >= 48u * 200u && synth.length() <= 48u * 300u);
    const uint64_t fixed = synth.length();
    VocalProfile fast;
    fast.speed = 2.0f;
    synth.start(&a, 1, fast);
    CHECK(synth.length() == fixed);
    const PhonemeNote free = note(Phoneme::A), longer = note(Phoneme::A, 1200.0f);
    synth.start(&free, 1, VocalProfile());
    const uint64_t normal = synth.length();
    synth.start(&free, 1, fast);
    const uint64_t half = synth.length();
    synth.start(&longer, 1, VocalProfile());
    CHECK(synth.length() - fixed == 48000u);
    const double vowel = 48.0 * yr::detail::phonemeData(Phoneme::A).durationMS;
    CHECK(std::fabs(double(normal - half) - 0.5 * vowel) <= 2.0);
    // 끝을 넘겨 부르면 남은 만큼만, 뒤는 0
    synth.start(&a, 1, VocalProfile());
    Array<float> pcm;
    pcm.resize(size_t(fixed) + 100);
    for (float& v : pcm) { v = 9.0f; }
    CHECK(synth.render(pcm.data(), uint32_t(pcm.size())) == fixed && synth.done());
    for (size_t i = size_t(fixed); i < pcm.size(); ++i) { CHECK(pcm[i] == 0.0f); }
    CHECK(synth.render(buffer, 64) == 0);
    // 레이트는 끝값으로 자름
    CHECK(SpeechSynth(1).rate() == 8000 && SpeechSynth(1000000).rate() == 192000);
}

// ---------------------------------------------------------------- 공명

/// 선형 예측(자기상관, 차수 12)으로 본 스펙트럼 겉모습의 봉우리를 낮은 것부터.
static int peaks(const Array<float>& pcm, double rate, size_t begin, size_t end, double* out, int max) {
    constexpr int ORDER = 12;
    double r[ORDER + 1] = {}, a[ORDER + 1] = { 1.0 };
    Array<double> x;
    for (size_t i = begin; i < end; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2.0 * PI * double(i - begin) / double(end - begin - 1));
        x.pushBack(w * (pcm[i] - 0.95 * pcm[i - 1]));
    }
    for (int k = 0; k <= ORDER; ++k) {
        for (size_t i = size_t(k); i < x.size(); ++i) { r[k] += x[i] * x[i - k]; }
    }
    double error = r[0] * (1.0 + 1e-9);
    for (int i = 1; i <= ORDER; ++i) {
        double acc = r[i];
        for (int j = 1; j < i; ++j) { acc += a[j] * r[i - j]; }
        const double k = -acc / error;
        double next[ORDER + 1];
        for (int j = 0; j <= ORDER; ++j) { next[j] = a[j]; }
        for (int j = 1; j < i; ++j) { next[j] = a[j] + k * a[i - j]; }
        next[i] = k;
        for (int j = 0; j <= ORDER; ++j) { a[j] = next[j]; }
        error *= 1.0 - k * k;
    }
    int count = 0;
    double before2 = 0, before = 0;
    for (double hz = 150.0; hz < 0.5 * rate && count < max; hz += 5.0) {
        double re = 0, im = 0;
        for (int k = 0; k <= ORDER; ++k) {
            re += a[k] * std::cos(2.0 * PI * hz * k / rate);
            im -= a[k] * std::sin(2.0 * PI * hz * k / rate);
        }
        const double level = 1.0 / (re * re + im * im);
        if (before > before2 && before >= level && hz > 160.0) { out[count++] = hz - 5.0; }
        before2 = before;
        before = level;
    }
    return count;
}

static void testFormants() {
    Array<PhonemeNote> notes;
    Array<float> pcm;
    SpeechSynth synth(10000);
    const float tracts[] = { 1.0f, 0.86f };
    for (const float tract : tracts) {
        for (int p = int(Phoneme::A); p <= int(Phoneme::E); ++p) {
            notes.clear();
            notes.pushBack(note(Phoneme(p), 1000.0f));
            VocalProfile v;
            v.pitchHz = 90.0f;
            v.tractLength = tract;
            say(&synth, notes, v, &pcm);
            double found[3] = {};
            const int n = peaks(pcm, 10000.0, 2000, 8000, found, 3);
            const yr::detail::PhonemeData& d = yr::detail::phonemeData(Phoneme(p));
            const double f1 = d.formant[0] / tract, f2 = d.formant[1] / tract;
            std::printf("%s tract %.2f: F1 %.0f (table %.0f), F2 %.0f (table %.0f)\n", yr::phonemeSymbol(Phoneme(p)), tract, found[0], f1, found[1], f2);
            CHECK(n >= 2);
            CHECK(std::fabs(found[0] - f1) < 0.12 * f1);
            CHECK(std::fabs(found[1] - f2) < 0.08 * f2);
        }
    }
}

// ---------------------------------------------------------------- 높이

/// 자기상관이 가장 큰 주기로 잰 높이(Hz).
static double pitchOf(const Array<float>& pcm, double rate, size_t begin, size_t end, double lo, double hi) {
    const size_t from = size_t(rate / hi), to = size_t(rate / lo) + 1;
    Array<double> r;
    size_t best = from + 1;
    for (size_t lag = from; lag <= to; ++lag) {
        double sum = 0;
        for (size_t i = begin; i < end; ++i) { sum += double(pcm[i]) * pcm[i + lag]; }
        r.pushBack(sum);
        if (lag > from && lag < to && sum > r[best - from]) { best = lag; }
    }
    const double a = r[best - from - 1], b = r[best - from], c = r[best - from + 1];
    return rate / (double(best) + 0.5 * (a - c) / (a - 2.0 * b + c));
}

static void testPitch() {
    Array<PhonemeNote> notes;
    Array<float> pcm;
    SpeechSynth synth(48000);
    const float pitches[] = { 80.0f, 120.0f, 210.0f, 280.0f };
    const float offsets[] = { 0.0f, 7.0f, -5.0f };
    for (const float pitch : pitches) {
        for (const float offset : offsets) {
            for (int k = 0; k < 2; ++k) {
                notes.clear();
                notes.pushBack(note(Phoneme::A, 1000.0f, offset));
                VocalProfile v;
                v.pitchHz = pitch;
                v.pitchRange = k ? 0.0f : 1.0f;
                say(&synth, notes, v, &pcm);
                const double expected = pitch * std::pow(2.0, k ? 0.0 : offset / 12.0);
                const double hz = pitchOf(pcm, 48000.0, 9600, 38400, 0.75 * expected, 1.4 * expected);
                if (std::fabs(hz - expected) >= 0.015 * expected) { std::printf("pitch %.1f, expected %.1f\n", hz, expected); }
                CHECK(std::fabs(hz - expected) < 0.015 * expected);
            }
        }
    }
}

int main() {
    testIpa();
    testRepeat();
    testRange();
    testLength();
    testFormants();
    testPitch();
    std::printf("%s: %ld checks, %ld failed\n", g_failed ? "FAIL" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
