#ifndef YR_INPUT_RECORD_H_
#define YR_INPUT_RECORD_H_

// 입력 녹화 자료(spec-42 IG-1). Window::startInputRecording 이 창에 들어간 입력을 여기에 이어 쓰고, InputReplay(scene)가 TL 위에서
// 다시 넣습니다.
//
// 무엇을 남기나: 공통 입력 층(실제 입력 막기를 지난 뒤)에서 상태를 바꾼 입력만 — 실제 입력과 합성 입력(IG-0) 둘 다. 손조합 결과는
// 글(TEXT·COMPOSITION)로 남습니다. 응용이 부른 cancelComposition 은 응용 동작이라 남기지 않습니다(재생에서도 응용이 다시 부름).
// 프레임: records 의 frame 은 그 입력이 들어간 pollEvents 의 녹화 프레임 번호(시작 뒤 endInputFrame 을 부른 횟수)이고,
// frameDts[f] 는 프레임 f 끝에 응용이 넘긴 dt 입니다.
// 터치: 실제 터치의 플랫폼 번호는 2^61 아래로, 합성 터치 번호는 2^61 을 더해 남깁니다(재생에서는 모두 합성 터치로 들어가되 둘이 다른
// 터치로 남음 — 2^61 을 넘는 번호끼리는 겹칠 수 있음).

#include <cstddef>
#include <cstdint>
#include "yr_gui.h"
#include "../core/yr_array.h"

namespace yr {

    class Window;

    /// 녹화 레코드 하나.
    struct InputRecord {
        enum class Type : uint8_t {
            /// event(IG-0 InputEvent 와 같음).
            EVENT,
            /// 조합 중 글을 바꿈: InputRecording::chars 의 [textStart, textStart + textSize) 와 cursor(textSize 0 = 조합 없음).
            COMPOSITION,
            /// 클립보드 읽기에 돌려준 글: InputRecording::utf8 의 [textStart, textStart + textSize).
            CLIPBOARD,
            /// 눌린 키·버튼·터치를 모두 뗌(포커스를 잃을 때·실제 입력 막기를 켤 때). 그 안의 떼기는 따로 남기지 않습니다.
            RELEASE_ALL,
        };
        Type type = Type::EVENT;
        InputEvent event;
        uint32_t textStart = 0, textSize = 0, cursor = 0;
        uint32_t frame = 0;
    };

    /// 녹화 자료. 응용이 가지고, 녹화하는 동안 창이 이어 씁니다(녹화 중에는 손대지 마십시오).
    class InputRecording {
    public:
        enum class LoadResult : uint32_t {
            OK,
            /// 이 꼴의 자료가 아님(머리 표식).
            MAGIC,
            /// 모르는 판.
            VERSION,
            /// 길이가 모자라거나 남음.
            TRUNCATED,
            /// 모르는 종류·키·버튼, 풀·프레임 범위 밖, 프레임이 거꾸로 감.
            RANGE,
        };

        /// startInputRecording 때의 창(프레임버퍼) 크기.
        int32_t width = 0, height = 0;
        /// 응용이 넣는 시드(엔진은 쓰지 않고 함께 남기기만).
        uint64_t seed = 0;
        /// 들어간 순서. frame 은 줄지 않습니다.
        Array<InputRecord> records;
        /// 조합 글자 풀.
        Array<char32_t> chars;
        /// 클립보드 글 풀(UTF-8).
        Array<char> utf8;
        /// 프레임마다의 dt(ns).
        Array<uint64_t> frameDts;

        /// 모두 비웁니다(크기·시드 포함).
        void clear();
        /// 바이트 배열로 씁니다(out 을 덮어씀, 작은 끝). out 이 nullptr 이면 아무것도.
        void save(Array<uint8_t>* out) const;
        /// 바이트 배열에서 읽습니다. 실패하면 내용은 그대로.
        LoadResult load(const uint8_t* data, size_t size);
    };

    /// 코드로 짓는 입력 각본(spec-42 IG-2) — 녹화와 같은 InputRecording 을 만들어 InputReplay 로 재생합니다.
    /// 시간은 ns: wait 가 지금 프레임을 닫고(그 간격이 프레임 dt) 시각을 옮깁니다. 같은 시각에 넣은 것은 같은 프레임(같은 pollEvents)에
    /// 넣은 순서대로 들어갑니다. 마지막 wait 뒤에 넣은 것은 각본 끝 시각(길이)에 나옵니다. 창 크기·시드는 build 뒤 응용이 적습니다.
    class InputScriptBuilder {
    public:
        /// ns 만큼 시각을 옮깁니다(0 이면 아무것도).
        void wait(uint64_t ns);
        /// 사건 하나. 모르는 kind·범위 밖 touchId 는 넣지 않습니다(YR_DEBUG_ALERT, injectInput 과 같음).
        void input(const InputEvent& event);
        /// 조합 중 글(size 0 = 조합 없음, cursor 는 0~size 로 자름).
        void composition(const char32_t* text, size_t size, uint32_t cursor);
        /// 다음 클립보드 읽기의 답.
        void clipboard(const char* textu8, size_t length);
        /// 눌린 키·버튼·터치를 모두 뗌.
        void releaseAll();
        /// 같은 프레임에 누름 + 뗌.
        void tap(Key key);
        /// 같은 프레임에 커서를 pos 로 + 누름 + 뗌.
        void click(vec2 pos, MouseButton button = MouseButton::LEFT);
        /// 확정 문자들(TEXT 하나씩).
        void text(const char32_t* text, size_t size);
        /// 지은 것을 out 에 옮기고(out 의 앞 내용은 버림) 빌더를 비웁니다. out 이 nullptr 이면 아무것도.
        void build(InputRecording* out);

    private:
        InputRecording rec;
    };

    namespace detail {
        /// 레코드 하나를 창의 합성 입력 줄에 넣습니다(InputReplay 용 — 공개 inject* 로 못 넣는 RELEASE_ALL 까지). 범위 밖 번호는 무시.
        void injectRecord(Window& window, const InputRecording& recording, uint32_t index);
        /// 「모두 떼기」를 창의 합성 입력 줄에 넣습니다(InputScriptLeaf 가 중간에 떼일 때).
        void injectReleaseAll(Window& window);
    }
}

#endif
