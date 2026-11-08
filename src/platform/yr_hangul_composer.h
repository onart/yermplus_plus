#ifndef YR_HANGUL_COMPOSER_H_
#define YR_HANGUL_COMPOSER_H_

// 한글 두벌식 손조합(spec-08a P6, Q5-1). PC(win·linux) 창이 WindowCreationOptions::handComposition 일 때 날 키를 받아
// 엔진 안에서 조합합니다(OS IME 를 쓰지 않음). 플랫폼과 무관한 오토마타만 여기 있고, 키를 넣고 결과를 InputState 에 내는 것은
// yr_gui_pc.cpp 입니다. 직접 짠 것입니다(libhangul 등 LGPL 을 쓰지 않음).
//
// 규칙(표준 두벌식, 조합 중인 한 음절만 들고 있음):
//   - 자음 다음 자음: 앞 자음을 확정하고 새 자음(된소리·겹자음을 자음끼리 만들지 않음 — 된소리는 Shift).
//   - 모음 다음 모음: 겹모음(ㅘ ㅙ ㅚ ㅝ ㅞ ㅟ ㅢ)이 되면 합치고, 아니면 앞을 확정하고 새 모음. 초성 없는 모음도 홀로 조합합니다.
//   - 초성+중성 다음 자음: 받침이 될 수 있으면 받침(ㄸ ㅃ ㅉ 는 못 됨 → 확정하고 새 초성). 받침 다음 자음: 겹받침(ㄳ ㄵ ㄶ ㄺ ㄻ ㄼ
//     ㄽ ㄾ ㄿ ㅀ ㅄ)이 되면 합치고, 아니면 확정하고 새 초성. 초성 없는 모음 다음 자음은 확정하고 새 초성.
//   - 받침 다음 모음(도깨비불): 받침(겹받침이면 뒤 낱자)을 떼어 새 음절의 초성으로 옮기고 앞 음절을 확정합니다.
//   - 백스페이스: 이번 음절에 넣은 낱자를 하나씩 뺍니다(닭 → 달 → 다 → ㄷ → 없음). 도깨비불로 옮겨 온 음절은 옮긴 초성부터입니다.
// 조합 중 글자는 음절(U+AC00~)이나, 초성·중성만 있으면 호환 자모(U+3131~)입니다.

#include <cstdint>
#include <vector>

namespace yr::detail {

    class HangulComposer {
        public:
            /// 두벌식 키 하나. letter 는 'a'~'z'(자판의 글쇠, 대소문자 무관 — 된소리·ㅒ·ㅖ 는 shift). 자모 글쇠가 아니면
            /// false 이고 아무것도 바꾸지 않습니다(부르는 쪽이 flush 하고 그 키를 그대로 씀). 확정된 글자는 committed 뒤에 붙습니다.
            bool key(char letter, bool shift, std::vector<char32_t>* committed) {
                if (letter >= 'A' && letter <= 'Z') { letter = char(letter - 'A' + 'a'); }
                if (letter < 'a' || letter > 'z') { return false; }
                static const int8_t PLAIN[26] = {
                    // a     b       c   d   e  f  g   h      i      j      k      l       m       n       o      p
                    6, V + 17, 14, 11, 3, 5, 18, V + 8, V + 2, V + 4, V + 0, V + 20, V + 18, V + 13, V + 1, V + 5,
                    // q r  s  t   u      v   w   x   y       z
                    7, 0, 2, 9, V + 6, 17, 12, 16, V + 12, 15,
                };
                int8_t j = PLAIN[letter - 'a'];
                if (shift) {
                    if (letter == 'q') { j = 8; }
                    else if (letter == 'w') { j = 13; }
                    else if (letter == 'e') { j = 4; }
                    else if (letter == 'r') { j = 1; }
                    else if (letter == 't') { j = 10; }
                    else if (letter == 'o') { j = V + 3; }
                    else if (letter == 'p') { j = V + 7; }
                }
                if (!apply(j)) {
                    // 이 음절에 못 붙음: 확정하고 남은 것(새 음절)으로 다시
                    if (j < V || t_ < 0) {
                        committed->push_back(composing());
                        n_ = 0;
                        l_ = v_ = t_ = -1;
                        apply(j);
                    }
                    else {
                        // 도깨비불: 받침(겹받침이면 뒤 낱자)을 새 초성으로
                        int8_t first = 0, moved = 0;
                        split(t_, &first, &moved);
                        t_ = first;
                        committed->push_back(composing());
                        n_ = 0;
                        l_ = v_ = t_ = -1;
                        apply(moved);
                        apply(j);
                    }
                }
                return true;
            }

            /// 조합 중이면 이번 음절의 마지막 낱자를 빼고 true. 조합이 없으면 false(백스페이스는 부르는 쪽 몫).
            bool backspace() {
                if (n_ == 0) { return false; }
                const uint8_t n = uint8_t(n_ - 1);
                int8_t seq[MAX];
                for (uint8_t i = 0; i < n; ++i) { seq[i] = seq_[i]; }
                n_ = 0;
                l_ = v_ = t_ = -1;
                for (uint8_t i = 0; i < n; ++i) { apply(seq[i]); }
                return true;
            }

            /// 조합 중 글자를 확정으로 내고 비웁니다(자모 아닌 키·커서 이동·한/영 바꿈 등). 없으면 아무것도 안 붙임.
            void flush(std::vector<char32_t>* committed) {
                if (n_ == 0) { return; }
                committed->push_back(composing());
                reset();
            }

            /// 조합을 보내지 않고 버립니다(Window::cancelComposition — 입력칸이 보이던 글을 이미 확정으로 넣음).
            void reset() {
                n_ = 0;
                l_ = v_ = t_ = -1;
            }

            /// 조합 중 글자. 없으면 0.
            char32_t composing() const {
                if (n_ == 0) { return 0; }
                if (l_ >= 0 && v_ >= 0) { return char32_t(0xAC00 + (l_ * 21 + v_) * 28 + (t_ > 0 ? t_ : 0)); }
                if (l_ >= 0) { return CHO_COMPAT[l_]; }
                return char32_t(0x314F + v_);
            }

        private:
            static constexpr int8_t V = 32;   // 낱자 번호: 자음 = 초성 번호(0~18), 모음 = V + 중성 번호(0~20)
            static constexpr uint8_t MAX = 8; // 한 음절의 낱자는 다섯 넘지 않음(초성·겹모음 둘·겹받침 둘)

            static constexpr char32_t CHO_COMPAT[19] = {
                0x3131, 0x3132, 0x3134, 0x3137, 0x3138, 0x3139, 0x3141, 0x3142, 0x3143, 0x3145,
                0x3146, 0x3147, 0x3148, 0x3149, 0x314A, 0x314B, 0x314C, 0x314D, 0x314E,
            };

            /// 낱자 하나를 이 음절에 붙임. 못 붙으면 false(상태 그대로).
            bool apply(int8_t j) {
                if (j < V) {
                    if (v_ < 0) {
                        if (l_ >= 0) { return false; }       // 자음 다음 자음
                        l_ = j;
                    }
                    else if (l_ < 0) { return false; }       // 초성 없는 모음 다음 자음
                    else if (t_ < 0) {
                        static const int8_t CHO_TO_JONG[19] = { 1, 2, 4, 7, 0, 8, 16, 17, 0, 19, 20, 21, 22, 0, 23, 24, 25, 26, 27 };
                        if (CHO_TO_JONG[j] == 0) { return false; }   // ㄸ ㅃ ㅉ
                        t_ = CHO_TO_JONG[j];
                    }
                    else {
                        const int8_t c = combineJong(t_, j);
                        if (c < 0) { return false; }
                        t_ = c;
                    }
                }
                else {
                    const int8_t m = int8_t(j - V);
                    if (t_ >= 0) { return false; }           // 받침 다음 모음(도깨비불은 부르는 쪽)
                    if (v_ < 0) { v_ = m; }
                    else {
                        const int8_t c = combineVowel(v_, m);
                        if (c < 0) { return false; }
                        v_ = c;
                    }
                }
                seq_[n_++] = j;
                return true;
            }

            static int8_t combineVowel(int8_t a, int8_t b) {
                if (a == 8) { return b == 0 ? 9 : b == 1 ? 10 : b == 20 ? 11 : -1; }     // ㅗ + ㅏ ㅐ ㅣ
                if (a == 13) { return b == 4 ? 14 : b == 5 ? 15 : b == 20 ? 16 : -1; }   // ㅜ + ㅓ ㅔ ㅣ
                if (a == 18) { return b == 20 ? 19 : -1; }                               // ㅡ + ㅣ
                return -1;
            }

            /// 받침 t 에 초성 번호 c 를 더한 겹받침(없으면 -1).
            static int8_t combineJong(int8_t t, int8_t c) {
                if (t == 1) { return c == 9 ? 3 : -1; }                                  // ㄱㅅ
                if (t == 4) { return c == 12 ? 5 : c == 18 ? 6 : -1; }                  // ㄴㅈ ㄴㅎ
                if (t == 8) {                                                            // ㄹ + ㄱ ㅁ ㅂ ㅅ ㅌ ㅍ ㅎ
                    return c == 0 ? 9 : c == 6 ? 10 : c == 7 ? 11 : c == 9 ? 12 : c == 16 ? 13 : c == 17 ? 14 : c == 18 ? 15 : -1;
                }
                if (t == 17) { return c == 9 ? 18 : -1; }                                // ㅂㅅ
                return -1;
            }

            /// 받침을 (남는 받침, 옮길 초성)으로. 홑받침이면 남는 받침은 0.
            static void split(int8_t t, int8_t* first, int8_t* moved) {
                static const int8_t FIRST[28] = { 0, 0, 0, 1, 0, 4, 4, 0, 0, 8, 8, 8, 8, 8, 8, 8, 0, 0, 17, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
                static const int8_t MOVED[28] = { -1, 0, 1, 9, 2, 12, 18, 3, 5, 0, 6, 7, 9, 16, 17, 18, 6, 7, 9, 9, 10, 11, 12, 14, 15, 16, 17, 18 };
                *first = FIRST[t];
                *moved = MOVED[t];
            }

            int8_t seq_[MAX] = {};
            uint8_t n_ = 0;
            int8_t l_ = -1, v_ = -1, t_ = -1;   // 초성·중성·받침 번호(받침 0 은 쓰지 않음 — 없으면 -1)
    };

}

#endif // YR_HANGUL_COMPOSER_H_
