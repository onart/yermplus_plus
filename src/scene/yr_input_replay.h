#ifndef YR_INPUT_REPLAY_H_
#define YR_INPUT_REPLAY_H_

// 입력 재생(spec-42 IG-1): 녹화(InputRecording)를 타임라인(spec-41 TL) 위에서 다시 창에 넣습니다.
//
// 레코드마다 TL 사건 하나(id = 레코드 번호)를 둡니다. 사건 시각은 그 레코드의 프레임 앞까지의 dt 합이고, 길이는 dt 총합(0 이면 1 ns)인
// 한 번 재생(ONCE) 타임라인입니다. 그래서 play() 가 첫 프레임의 입력을, 프레임 j 의 update(녹화 dt_j) 가 프레임 j+1 의 입력을 내고,
// 나온 레코드는 IG-0 합성 입력 줄로 들어가 다음 pollEvents 에서 실제 입력과 같은 길로 갑니다. 녹화와 같은 dt 열로 돌리면 프레임 나눔까지
// 같고, 다른 dt 면 시간 기준입니다(dt 를 녹화 값으로 몰지는 응용이 고름 — recording.frameDts).
// 쓰는 자리: 녹화를 시작한 자리와 같은 곳(pollEvents 앞)에서 play, 프레임마다 pollEvents 뒤 update. 녹화 자료와 창은 재생하는 동안
// 살아 있어야 하고(감지하지 않음), 재생기는 load 뒤 옮기지 마십시오(타임라인을 안에 가짐 — 복사·이동 없음).
// 재생 중 실제 입력을 섞지 않으려면 창의 blockRealInput(true). 게임 상태(시드 등)를 맞추는 것은 응용의 몫입니다.

#include <cstddef>
#include <cstdint>
#include "yr_timeline.h"

namespace yr {

    class Window;
    class InputRecording;

    class InputReplay {
    public:
        enum class Result : uint32_t {
            OK,
            /// 창이 없음(nullptr).
            NO_WINDOW,
            /// 타임라인을 짓지 못함(레코드 프레임이 거꾸로 가거나 frameDts 길이를 넘음 포함).
            TIMELINE,
        };

        InputReplay() = default;
        InputReplay(const InputReplay&) = delete;
        InputReplay& operator=(const InputReplay&) = delete;
        InputReplay(InputReplay&&) = delete;
        InputReplay& operator=(InputReplay&&) = delete;

        /// 녹화와 창을 받아 타임라인을 짓습니다(재생은 play 부터). 실패하면 앞의 것을 버리고 비어 있음.
        Result load(const InputRecording& recording, Window* window);
        /// 처음부터: 창의 입력 상태를 빈 것으로 덮어쓰고(restoreInputState 0) 첫 프레임 입력을 넣습니다. 길이 0 녹화는 여기서 끝(finished).
        void play();
        /// dt(ns)만큼 진행하고 지난 레코드를 넣습니다.
        void update(uint64_t dtNs);
        void pause();
        void resume();
        /// 시각 t 로(길이로 자름): 그때까지의 레코드로 창 입력 상태를 덮어쓰고(콜백 없음) 아직 넣지 않은 합성 입력은 버립니다.
        /// 사건은 내지 않습니다. 게임 상태를 되돌리는 것은 응용의 몫.
        void seek(uint64_t timeNs);
        /// 16.16 고정소수(TimelinePlayer::SPEED_ONE = 1 배). 거꾸로 재생은 없음 — 음수는 YR_DEBUG_ALERT 뒤 무시.
        void setSpeed(int32_t speed);
        /// 끝(길이)에 닿음.
        bool finished() const;
        uint64_t time() const;
        /// 타임라인 길이(ns). load 전이면 0.
        uint64_t length() const;

    private:
        const InputRecording* rec = nullptr;
        Window* window = nullptr;
        Timeline timeline;
        TimelinePlayer player;
        /// 프레임 f 의 시작 시각(프레임 수 + 1 개).
        Array<uint64_t> frameStart;
    };
}

#endif
