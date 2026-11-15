#ifndef YR_TEXT_MIRROR_H_
#define YR_TEXT_MIRROR_H_

// OS IME 버퍼의 거울(spec-08a P6 R4). IME 가 가진 글(UTF-16 단위)과 조합 구역을 받을 때마다, 앞서 내보낸 확정 글과 비교해
// 지워진 만큼의 지우기 수와 새로 붙은 확정 문자를 냅니다. 버퍼를 확정마다 비우면(setState) IME 가 바깥 커서 변경으로 보고
// 조합을 끊으므로(S23 삼성 키보드 — 도깨비불 `다하` 가 `다 하` 로 쪼개짐), 버퍼는 그대로 두고 이 거울로 차이만 봅니다.
// 플랫폼과 무관합니다(android GameTextInput 이 씀).
//
// 확정 글 = 조합 구역 밖의 글(앞 + 뒤를 이음). 앞서 낸 확정 글과의 공통 앞부분 뒤를 지우고 새 글을 붙인 것으로 봅니다
// (끝에서 치는 한 줄 입력의 꼴. 커서를 옮겨 가운데를 고치면 그 뒤를 지웠다 다시 쓰는 것으로 나옴 — 결과 글은 같음).
// 지우기 수는 코드 포인트 단위(서로게이트 쌍 하나가 지우기 하나)이고, 공통 앞부분이 쌍 가운데서 끝나면 그 쌍 앞에서 자릅니다.

#include <cstdint>
#include <string>
#include "../core/yr_array.h"

namespace yr::detail {

    class TextMirror {
        public:
            /// IME 상태 하나. units·size 는 버퍼 전체(UTF-16), composeStart·composeEnd 는 조합 구역(단위 번호, 없으면 음수나
            /// 빈 구역). 지울 코드 포인트 수를 *erase 에, 새 확정 문자를 text 뒤에 붙입니다(짝 없는 서로게이트는 그대로 —
            /// 받는 쪽이 거름). 범위가 맞지 않는 구역은 없는 것으로 봅니다.
            void update(const char16_t* units, int32_t size, int32_t composeStart, int32_t composeEnd, uint32_t* erase, Array<char32_t>* text) {
                *erase = 0;
                if (size < 0) { size = 0; }
                int32_t cs = composeStart, ce = composeEnd;
                if (cs < 0 || ce < cs || ce > size) { cs = size; ce = size; }
                committed_.assign(units, units + cs);
                committed_.append(units + ce, units + size);

                size_t same = 0;
                const size_t limit = sent_.size() < committed_.size() ? sent_.size() : committed_.size();
                while (same < limit && sent_[same] == committed_[same]) { ++same; }
                if (same > 0 && isHigh(sent_[same - 1])) { --same; }   // 쌍 가운데서 끝나면 쌍 앞에서 자름

                for (size_t i = same; i < sent_.size(); ++i) {
                    if (isHigh(sent_[i]) && i + 1 < sent_.size() && isLow(sent_[i + 1])) { ++i; }
                    ++*erase;
                }
                for (size_t i = same; i < committed_.size(); ++i) {
                    const char16_t u = committed_[i];
                    if (isHigh(u) && i + 1 < committed_.size() && isLow(committed_[i + 1])) {
                        text->pushBack(char32_t(0x10000 + ((u - 0xD800) << 10) + (committed_[i + 1] - 0xDC00)));
                        ++i;
                    }
                    else {
                        text->pushBack(char32_t(u));
                    }
                }
                sent_.swap(committed_);
            }

            /// 버퍼를 비웠을 때(키보드를 내림 등). 앞서 낸 글을 잊습니다.
            void reset() { sent_.clear(); }

            /// 지금까지 낸 확정 글(UTF-16).
            const std::u16string& sent() const { return sent_; }

        private:
            static bool isHigh(char16_t u) { return u >= 0xD800 && u <= 0xDBFF; }
            static bool isLow(char16_t u) { return u >= 0xDC00 && u <= 0xDFFF; }

            std::u16string sent_;
            std::u16string committed_;   // update 안에서만(할당 재사용)
    };

}

#endif // YR_TEXT_MIRROR_H_
