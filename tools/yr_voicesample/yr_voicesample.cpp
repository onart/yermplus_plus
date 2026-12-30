// 목소리 합성기(spec-67 VW1)의 견본 도구. IPA 글을 WAV(모노 16 비트)로 냅니다.
//
//   yr_voicesample --list                         들어 있는 견본 문장
//   yr_voicesample --set <묶음> -o <파일.wav>      견본 묶음 하나를 한 파일로(사이에 쉼)
//   yr_voicesample --ipa <글.txt> -o <파일.wav>    파일(UTF-8)에 적은 IPA 글 — Windows 명령줄은 IPA 글자를 잃어서 파일로 받음
//   yr_voicesample --bench                         Release 로 1 초 소리를 내는 데 드는 시간
//   목소리: --pitch Hz --range 배 --speed 배 --tract 배 --breath 0~1 --rough 0~1 --tremor 0~1 --seed 수, --rate 레이트
//
// 글 꼴: 빈칸으로 나눈 말마디마다 첫음절은 낮게, 둘째 음절은 높게(말마디가 된·거센소리나 마찰소리로 시작하면 처음부터 높게) 두고, 문장이 갈수록
//        조금씩 내립니다. 끝의 `?` 는 끝을 올리고 `.` 는 내리고 `!` 는 넓고 세게, `,` 는 짧은 쉼입니다.
//        이 억양은 견본을 듣기 위한 임시 규칙이고, 정식 운율은 VW2 입니다.

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "voice/yr_speech_synth.h"

using namespace yr;

namespace {
    struct Sample {
        const char* set;
        const char* hangul;
        const char* ipa;
    };
    constexpr Sample SAMPLES[] = {
        { "vowel",     "아, 에, 이, 오, 우, 으, 어", "a. e. i. o. u. ɯ. ʌ." },
        { "sonorant",  "마, 나, 라, 앙",             "ma. na. ɾa. aŋ." },
        { "sonorant",  "나무 아래 노란 나비",         "namu aɾe noɾan nabi." },
        { "sonorant",  "물, 말, 놀이",                "mul. mal. noɾi." },
        { "fricative", "사, 싸, 시, 씨, 하",          "sa. s͈a. ɕi. ɕ͈i. ha." },
        { "fricative", "시장에서 사과와 쌀을 샀어요",  "ɕidʑaŋesʌ saɡwawa s͈aɾɯl sas͈ʌjo." },
        { "stop",      "불, 뿔, 풀",                  "pul. p͈ul. pʰul." },
        { "stop",      "달, 딸, 탈",                  "tal. t͈al. tʰal." },
        { "stop",      "자다, 짜다, 차다",            "tɕada. t͈ɕada. tɕʰada." },
        { "talk",      "의사가 왜 웃어요?",           "ɰisaɡa we usʌjo?" },
        { "talk",      "밥 먹었어. 밥 먹었어?",       "pam mʌɡʌs͈ʌ. pam mʌɡʌs͈ʌ?" },
        { "talk",      "어서 와, 모험가!",            "ʌsʌ wa, moɦʌmɡa!" },
        { "talk",      "조심해! 뒤에 적이 있어!",      "tɕoɕimɦe! twie tɕʌɡi is͈ʌ!" },
        { "talk",      "보물 상자를 찾았다.",         "pomul saŋdʑaɾɯl tɕʰadʑat̚t͈a." },
    };

    bool isVowel(Phoneme p) { return detail::phonemeData(p).kind == detail::PhonemeKind::VOWEL; }

    /// 문장 부호까지 든 IPA 글을 음소 열로. 억양은 파일 머리의 임시 규칙.
    bool compose(const char* text, float speed, Array<PhonemeNote>* out) {
        Array<PhonemeNote> notes;
        size_t phraseBegin = 0;      // 문장의 첫 음소
        uint32_t wordCount = 0;      // 문장 안의 말마디 번호
        const char* at = text;
        while (*at) {
            char word[256];
            size_t n = 0;
            while (*at && !strchr(" .,?!", *at) && n + 1 < sizeof(word)) { word[n++] = *at++; }
            word[n] = 0;
            const size_t begin = notes.size();
            size_t error = 0;
            if (!parseIpa(word, &notes, &error)) {
                fprintf(stderr, "unknown symbol at byte %zu of \"%s\"\n", error, word);
                return false;
            }
            if (notes.size() > begin) {
                const Phoneme first = notes[begin].phoneme;
                const detail::PhonemeData& d = detail::phonemeData(first);
                const bool high = d.onsetPitch > 0.0f;
                uint32_t syllable = 0;
                for (size_t i = begin; i < notes.size(); ++i) {
                    if (!isVowel(notes[i].phoneme)) { continue; }
                    const float shape = syllable == 0 ? (high ? 3.0f : 0.0f) : (syllable == 1 ? 1.5f : 0.8f);
                    notes[i].pitch = shape - 0.8f * float(wordCount);
                    ++syllable;
                }
                ++wordCount;
            }
            char mark = 0;
            while (*at && strchr(" .,?!", *at)) {
                if (*at != ' ') { mark = *at; }
                ++at;
            }
            if (!mark && *at) { continue; }
            // ---- 마디·문장의 끝
            size_t last = notes.size();
            for (size_t i = phraseBegin; i < notes.size(); ++i) {
                if (isVowel(notes[i].phoneme)) { last = i; }
                if (mark == '!') {
                    notes[i].loudness += 2.0f;
                    notes[i].pitch = notes[i].pitch * 1.4f + 1.5f;
                }
            }
            if (last < notes.size()) {
                const float base = notes[last].pitch;
                // 끝 높이는 첫소리와 무관하게 목소리의 바닥 가까이
                const float floor = -0.8f * float(wordCount - 1) - 2.0f;
                const float end = mark == '?' ? base + 6.0f : (mark == ',' ? base + 1.0f : (floor < base - 1.5f ? floor : base - 1.5f));
                if (mark == '?') { notes[last].pitch = base - 1.0f; }
                const float vowelMS = detail::phonemeData(notes[last].phoneme).durationMS / speed;
                if (last + 1 < notes.size()) {
                    // 받침이 있으면 받침이 길어짐
                    PhonemeNote& coda = notes[notes.size() - 1];
                    const detail::PhonemeData& d = detail::phonemeData(coda.phoneme);
                    coda.pitch = end;
                    if (d.kind == detail::PhonemeKind::NASAL || d.kind == detail::PhonemeKind::LIQUID) { coda.durationMS = 175.0f / speed; }
                    notes[last].durationMS = (d.kind == detail::PhonemeKind::STOP ? 1.5f : 1.15f) * vowelMS;
                }
                else {
                    // 끝 홀소리를 둘로 나눠 뒤쪽에 끝 높이를 줌(합친 길이는 보통의 2.6 배)
                    notes[last].durationMS = 1.3f * vowelMS;
                    PhonemeNote tail = notes[last];
                    tail.pitch = end;
                    notes.insert(notes.begin() + last + 1, tail);
                }
            }
            PhonemeNote pause;
            pause.durationMS = mark == ',' ? 180.0f : 420.0f;
            notes.pushBack(pause);
            phraseBegin = notes.size();
            wordCount = 0;
        }
        for (const PhonemeNote& n : notes) { out->pushBack(n); }
        return true;
    }

    bool writeWav(const char* path, const Array<float>& pcm, uint32_t rate) {
        FILE* f = fopen(path, "wb");
        if (!f) { return false; }
        const uint32_t bytes = uint32_t(pcm.size() * 2);
        const uint32_t riff = 36 + bytes, format = 16, byteRate = rate * 2;
        const uint16_t pcmTag = 1, channels = 1, block = 2, bits = 16;
        fwrite("RIFF", 1, 4, f); fwrite(&riff, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f); fwrite(&format, 4, 1, f);
        fwrite(&pcmTag, 2, 1, f); fwrite(&channels, 2, 1, f); fwrite(&rate, 4, 1, f); fwrite(&byteRate, 4, 1, f);
        fwrite(&block, 2, 1, f); fwrite(&bits, 2, 1, f); fwrite("data", 1, 4, f); fwrite(&bytes, 4, 1, f);
        for (const float v : pcm) {
            const int16_t s = int16_t(v * 32767.0f);
            fwrite(&s, 2, 1, f);
        }
        return fclose(f) == 0;
    }
}

int main(int argc, char** argv) {
    VocalProfile profile;
    uint32_t rate = 48000;
    const char* set = nullptr;
    const char* ipa = nullptr;
    const char* output = nullptr;
    bool bench = false;
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        if (strcmp(a, "--list") == 0) {
            for (const Sample& s : SAMPLES) { printf("%-10s %s\n           %s\n", s.set, s.hangul, s.ipa); }
            return 0;
        }
        if (strcmp(a, "--bench") == 0) { bench = true; continue; }
        if (i + 1 >= argc) { fprintf(stderr, "missing value: %s\n", a); return 2; }
        const char* v = argv[++i];
        if (strcmp(a, "--set") == 0) { set = v; }
        else if (strcmp(a, "--ipa") == 0) { ipa = v; }
        else if (strcmp(a, "-o") == 0) { output = v; }
        else if (strcmp(a, "--rate") == 0) { rate = uint32_t(atoi(v)); }
        else if (strcmp(a, "--pitch") == 0) { profile.pitchHz = float(atof(v)); }
        else if (strcmp(a, "--range") == 0) { profile.pitchRange = float(atof(v)); }
        else if (strcmp(a, "--speed") == 0) { profile.speed = float(atof(v)); }
        else if (strcmp(a, "--tract") == 0) { profile.tractLength = float(atof(v)); }
        else if (strcmp(a, "--breath") == 0) { profile.breath = float(atof(v)); }
        else if (strcmp(a, "--rough") == 0) { profile.roughness = float(atof(v)); }
        else if (strcmp(a, "--tremor") == 0) { profile.tremor = float(atof(v)); }
        else if (strcmp(a, "--seed") == 0) { profile.seed = strtoull(v, nullptr, 10); }
        else { fprintf(stderr, "unknown option: %s\n", a); return 2; }
    }

    Array<PhonemeNote> notes;
    if (ipa) {
        char text[4096];
        FILE* f = fopen(ipa, "rb");
        if (!f) { fprintf(stderr, "cannot read: %s\n", ipa); return 1; }
        const size_t n = fread(text, 1, sizeof(text) - 1, f);
        fclose(f);
        text[n] = 0;
        if (!compose(text, profile.speed, &notes)) { return 1; }
    }
    for (const Sample& s : SAMPLES) {
        if (!bench && (!set || (strcmp(set, "all") != 0 && strcmp(set, s.set) != 0))) { continue; }
        if (!compose(s.ipa, profile.speed, &notes)) { return 1; }
    }
    if (notes.empty()) { fprintf(stderr, "nothing to say (--list, --set, --ipa)\n"); return 2; }

    SpeechSynth synth(rate);
    synth.start(notes.data(), uint32_t(notes.size()), profile);
    Array<float> pcm;
    pcm.resize(size_t(synth.length()));
    const auto t0 = std::chrono::steady_clock::now();
    synth.render(pcm.data(), uint32_t(pcm.size()));
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    const double sec = double(pcm.size()) / synth.rate();
    printf("%.2f s of sound, %.2f ms (%.3f ms per second of sound)\n", sec, ms, ms / sec);
    if (output && !writeWav(output, pcm, synth.rate())) { fprintf(stderr, "cannot write: %s\n", output); return 1; }
    return 0;
}
