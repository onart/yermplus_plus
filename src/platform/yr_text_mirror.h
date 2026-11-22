#ifndef YR_TEXT_MIRROR_H_
#define YR_TEXT_MIRROR_H_

// OS IME 버퍼의 거울(spec-08a P6 R4·R2). IME 가 가진 글(UTF-16 단위)·조합 구역·선택을 받을 때마다, 앞서 본 확정 글·선택과 비교해
// 캐럿 자리의 지우기(BACKSPACE·DEL 수)와 새로 붙은 확정 문자를 냅니다. 버퍼를 확정마다 비우면(setState) IME 가 바깥 커서 변경으로
// 보고 조합을 끊으므로(S23 삼성 키보드 — 도깨비불 `다하` 가 `다 하` 로 쪼개짐), 버퍼는 그대로 두고 이 거울로 차이만 봅니다.
// 버퍼는 입력칸의 글·선택으로 채워 둡니다(reset — Window::setTextContext). 빈 버퍼의 지우기는 gti 가 삼켜 키로 오지 않으므로(R2),
// 입력칸에 이미 있던 글을 지우려면 그 글이 버퍼에 있어야 합니다. 플랫폼과 무관합니다(android GameTextInput 이 씀).
//
// 확정 글 = 조합 구역 밖의 글(앞 + 뒤를 이음), 그 안의 캐럿 = 조합이 있으면 조합 자리, 없으면 IME 선택. 앞서 본 글과 비교해 바뀐
// 구역을 찾을 때 뒤의 공통 부분은 앞서 본 선택 끝과 새 캐럿의 뒤로, 앞의 공통 부분은 앞서 본 선택 시작 앞으로 한정합니다(캐럿에
// 붙여 읽음 — `aa` 의 가운데 캐럿에서 캐럿이 0 으로 가면 앞 `a` 를 BACKSPACE, 1 에 남으면 뒤 `a` 를 DEL). 바뀐 구역이
//   선택 없음: 캐럿에서 끝나면 그 길이만큼 BACKSPACE, 캐럿에서 시작하면 DEL, 그 뒤에 새 글.
//   선택 있음: 선택과 같으면 새 글이 있으면 문자만(입력칸이 선택을 갈음), 없으면 BACKSPACE 하나.
// 그 밖(캐럿에서 떨어진 바뀜)은 키로 나타낼 수 없어 아무것도 내지 않고 false — 받는 쪽은 IME 를 입력칸 글로 다시 채웁니다.
// 수는 코드 포인트 단위(서로게이트 쌍 하나가 하나)이고, 공통 부분이 쌍 가운데서 끝나면 쌍 바깥으로 자릅니다.

#include <cstdint>
#include "../core/yr_array.h"

namespace yr::detail {

    class TextMirror {
        public:
            /// IME 상태 하나. units·size 는 버퍼 전체(UTF-16), composeStart·composeEnd 는 조합 구역(단위 번호, 없으면 음수나
            /// 빈 구역), selectionStart·selectionEnd 는 IME 선택(단위 번호, 순서 무관, 음수면 글 끝). 앞 지우기 수를 *erase 에,
            /// 뒤 지우기 수를 *eraseForward 에, 새 확정 문자를 text 뒤에 붙입니다(짝 없는 서로게이트는 그대로 — 받는 쪽이 거름).
            /// 범위가 맞지 않는 구역은 없는 것으로 봅니다. 캐럿으로 나타낼 수 없는 바뀜이면 false(아무것도 내지 않음). 어느 쪽이든
            /// 이 상태를 본 것으로 둡니다.
            bool update(const char16_t* units, int32_t size, int32_t composeStart, int32_t composeEnd, int32_t selectionStart, int32_t selectionEnd,
                uint32_t* erase, uint32_t* eraseForward, Array<char32_t>* text) {
                *erase = 0;
                *eraseForward = 0;
                if (size < 0) { size = 0; }
                int32_t cs = composeStart, ce = composeEnd;
                if (cs < 0 || ce < cs || ce > size) { cs = size; ce = size; }
                committed_.clear();
                for (int32_t i = 0; i < cs; ++i) { committed_.pushBack(units[i]); }
                for (int32_t i = ce; i < size; ++i) { committed_.pushBack(units[i]); }
                int32_t na, nb;
                if (ce > cs) { na = cs; nb = cs; }
                else { order(selectionStart, selectionEnd, int32_t(committed_.size()), &na, &nb); }

                const size_t oldLen = sent_.size(), newLen = committed_.size();
                const size_t a = size_t(selStart_), b = size_t(selEnd_);
                // 뒤 공통(앞서 본 선택 끝과 새 캐럿 뒤로), 앞 공통(앞서 본 선택 시작 앞으로)
                size_t s = 0;
                while (s < oldLen - b && s < newLen - size_t(nb) && sent_[oldLen - 1 - s] == committed_[newLen - 1 - s]) { ++s; }
                if (s > 0 && isLow(sent_[oldLen - s])) { --s; }   // 쌍 가운데서 시작하면 쌍 뒤로
                size_t p = 0;
                while (p < a && p < newLen - s && sent_[p] == committed_[p]) { ++p; }
                if (p > 0 && isHigh(sent_[p - 1])) { --p; }   // 쌍 가운데서 끝나면 쌍 앞으로
                const size_t removedEnd = oldLen - s, insertedEnd = newLen - s;

                bool same = oldLen == newLen;
                for (size_t i = 0; same && i < oldLen; ++i) { same = sent_[i] == committed_[i]; }
                bool ok = true;
                if (same) {}   // 선택만 옮김
                else if (a == b) {
                    if (removedEnd == a) { *erase = count(sent_, p, removedEnd); }
                    else if (p == a) { *eraseForward = count(sent_, p, removedEnd); }
                    else { ok = false; }
                }
                else if (p == a && removedEnd == b) {
                    if (insertedEnd == p) { *erase = 1; }
                }
                else { ok = false; }
                if (ok && !same) {
                    for (size_t i = p; i < insertedEnd; ++i) {
                        const char16_t u = committed_[i];
                        if (isHigh(u) && i + 1 < insertedEnd && isLow(committed_[i + 1])) {
                            text->pushBack(char32_t(0x10000 + ((u - 0xD800) << 10) + (committed_[i + 1] - 0xDC00)));
                            ++i;
                        }
                        else {
                            text->pushBack(char32_t(u));
                        }
                    }
                }
                sent_.swap(committed_);
                selStart_ = na;
                selEnd_ = nb;
                return ok;
            }

            /// IME 버퍼를 이 글·선택으로 썼을 때(입력칸 글로 채움·조합을 끝냄). 선택은 순서 무관, 음수면 글 끝.
            void reset(const char16_t* units, int32_t size, int32_t selectionStart, int32_t selectionEnd) {
                sent_.clear();
                for (int32_t i = 0; i < size; ++i) { sent_.pushBack(units[i]); }
                order(selectionStart, selectionEnd, int32_t(sent_.size()), &selStart_, &selEnd_);
            }

            /// 버퍼를 비웠을 때(키보드를 띄우기 전 등).
            void reset() {
                sent_.clear();
                selStart_ = 0;
                selEnd_ = 0;
            }

            /// 지금까지 본 확정 글(UTF-16)과 그 안의 선택(시작 ≤ 끝).
            const Array<char16_t>& sent() const { return sent_; }
            int32_t selectionStart() const { return selStart_; }
            int32_t selectionEnd() const { return selEnd_; }

        private:
            static bool isHigh(char16_t u) { return u >= 0xD800 && u <= 0xDBFF; }
            static bool isLow(char16_t u) { return u >= 0xDC00 && u <= 0xDFFF; }
            /// [from, to) 의 코드 포인트 수.
            static uint32_t count(const Array<char16_t>& u, size_t from, size_t to) {
                uint32_t n = 0;
                for (size_t i = from; i < to; ++i) {
                    if (isHigh(u[i]) && i + 1 < to && isLow(u[i + 1])) { ++i; }
                    ++n;
                }
                return n;
            }
            /// 선택 둘을 [0, size] 안의 시작 ≤ 끝으로.
            static void order(int32_t x, int32_t y, int32_t size, int32_t* lo, int32_t* hi) {
                if (x < 0 || x > size) { x = size; }
                if (y < 0 || y > size) { y = size; }
                *lo = x < y ? x : y;
                *hi = x < y ? y : x;
            }

            Array<char16_t> sent_;
            Array<char16_t> committed_;   // update 안에서만(할당 재사용)
            int32_t selStart_ = 0, selEnd_ = 0;
    };

}

#endif // YR_TEXT_MIRROR_H_
