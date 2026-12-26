#ifndef YR_UI_DRIVE_RECORD_H_
#define YR_UI_DRIVE_RECORD_H_

// 사람이 UI 로 한 것을 「id + 동작 + 값」으로 녹화하고 Root::drive 로 재생하기(spec-66 UD2). 자리를 적지 않으므로 배치·창 크기가 바뀌어도 됩니다.
//
//   ui::DriveRecording rec;
//   ui::DriveRecorder recorder;
//   recorder.add(&root, "main");
//   recorder.start(&rec);
//   프레임마다: input.feed(window);  recorder.update(dt);      // feed 뒤
//   recorder.stop();  String json = rec.save();
//
//   ui::DriveReplay replay;
//   replay.add(&root, "main");
//   replay.setInput(&input);                                   // 있으면 위 루트의 모달까지 봄
//   replay.play(rec, MY_TAG);                                  // ui::setDriveEnabled(true) 여야 함
//   프레임마다: replay.update(dt);  root.update();             // feed 자리
//
// 녹화: 사람(EventSource::USER, 합성 입력도)이 일으킨 이벤트를 핸들러보다 먼저 적습니다. drive 로 한 것은 적지 않습니다.
//   체크는 뒤집기가 아니라 결과 값으로, 글은 글 전체로 남습니다. 같은 칸에 이어서 친 글은 마지막 것 하나로, number 의 끌기도 마지막 값 하나로
//   합치고, slider 는 끄는 모습이 남게 프레임마다 하나씩 둡니다. number 의 재생은 늘 SUBMIT 까지 냅니다(바깥을 눌러 확정한 것도).
//   적지 않는 것: 스크롤·칸 나눔·창 옮기기와 크기·끌어다 놓기·포커스·오른쪽 단추(CONTEXT). 오른쪽 단추로 연 메뉴에서 고른 것은 적히지만,
//   재생할 때 응용이 메뉴를 열어 주지 않으면 HIDDEN 으로 기다리다 실패합니다. 이런 것까지면 입력 녹화(yr_input_record.h)를 쓰십시오.
//   id 로 다시 찾을 수 없는 성분(id 가 없거나 겹친 것 가운데 뒤의 것)은 적지 못하고 skipped 로 셉니다(처음 한 번 로그).
//   **친 글이 그대로 파일에 남습니다.** 비밀번호 같은 칸에는 속성 record="false" 를 두십시오(그 성분과 하위를 적지 않고 세지도 않음).
//   사용자 성분은 Element::onRecord 를 채우면 적힙니다(onDrive 의 짝).
// 재생: update(dt) 가 지금 시각까지의 것을 차례로 drive 한 뒤 dt 만큼 나아갑니다. 녹화와 같은 dt 열이면 프레임 나눔도 같습니다.
//   아직 할 수 없으면(NOT_FOUND·HIDDEN·DISABLED·BLOCKED·COMPOSING·BUSY) 시각을 멈추고 다음 update 에 다시 합니다(WAITING). 그만큼 뒤도 밀립니다.
//   제한 시간을 넘기거나, 기다려도 소용없는 까닭(NOT_BUILT·TURNED_OFF·UNSUPPORTED·BAD_VALUE)이면 FAILED 로 멈춥니다.
//   녹화는 처음 화면 상태를 담지 않습니다. 같은 상태에서 시작하는 것은 응용의 몫입니다.
// 수명: 녹화 자료는 녹화·재생하는 동안, 재생기에 넣은 루트와 Input 은 remove·setInput(nullptr) 할 때까지 살아 있어야 합니다.
//   녹화기는 어느 쪽이 먼저 사라져도 됩니다. 핸들러 안에서 stop·play·remove 를 불러도 됩니다(녹화기·재생기를 없애는 것은 안 됨).
// 스레드: 루트를 쓰는 스레드. 빌드 스위치는 yr_ui_drive.h 와 같은 YR_UI_DRIVE 이고, 끄면 모두 아무 일도 하지 않습니다(start·play 는 false,
//   save 는 빈 글, load 는 NOT_BUILT). 런타임 스위치(setDriveEnabled)는 재생에만 걸립니다.
//
// 저장 꼴(JSON, 손으로 써도 됨 — // 주석 됨):
//   { "yermUiDrive": 1, "length": 5000, "records": [
//   {"t":1250,"root":"main","id":"volume","do":"number","value":0.3},
//   {"t":2000,"root":"main","id":"ok","do":"press"}
//   ]}
//   t·length 는 ms(소수 됨), t 는 줄지 않아야 하고 length 가 마지막 t 보다 작으면 t 까지입니다. root 는 없으면 "".
//   do(value): press · number(수) · checked(참거짓) · select(번호) · text(글) · submit · collapsed(참거짓) · close

#include <cstddef>
#include <cstdint>
#include "../core/yr_array.h"
#include "../core/yr_string.h"
#include "yr_ui_drive.h"

namespace yr::ui {

    class Element;
    class Input;
    class Root;
    struct Event;

    /// 녹화한 동작 하나. 동작이 쓰는 값 칸만 뜻이 있습니다(DriveCommand 와 같음).
    struct DriveRecord {
        /// 녹화 시작부터의 시각.
        uint64_t timeNs = 0;
        /// 루트의 이름(add 때 준 것)과 성분 id.
        String root, id;
        DriveAction action = DriveAction::PRESS;
        bool on = false;
        float number = 0;
        uint32_t index = 0;
        String text;

        /// 이 레코드의 글을 가리키는 명령.
        DriveCommand command() const;
    };

    class DriveRecording {
    public:
        enum class LoadResult : uint8_t {
            OK,
            /// 빌드에서 꺼짐.
            NOT_BUILT,
            /// JSON 이 아님(errorAt = 틀린 자리 바이트).
            SYNTAX,
            /// 이 꼴이 아니거나 모르는 판.
            FORMAT,
            /// 레코드 하나가 틀림: 모르는 do·빠지거나 종류가 다른 칸·거꾸로 가는 t(errorAt = 레코드 번호).
            RECORD,
        };

        Array<DriveRecord> records;
        uint64_t lengthNs = 0;

        void clear();
        /// JSON 글(레코드마다 한 줄).
        String save() const;
        /// 실패하면 내용은 그대로.
        LoadResult load(StringView textu8, size_t* errorAt = nullptr);
    };

    class DriveRecorder {
        friend class Root;
    public:
        DriveRecorder() = default;
        ~DriveRecorder();
        DriveRecorder(const DriveRecorder&) = delete;
        DriveRecorder& operator=(const DriveRecorder&) = delete;

        /// 루트를 이름과 함께 붙입니다. 이미 어느 녹화기에 붙은 루트거나 같은 이름이 있으면 false.
        bool add(Root* root, StringView name);
        void remove(Root* root);
        /// out 을 비우고 녹화를 시작합니다(시각 0). 녹화 중이었으면 앞의 것을 멈춥니다.
        bool start(DriveRecording* out);
        /// 시각을 옮깁니다(그 프레임의 입력을 준 뒤).
        void update(uint64_t dtNs);
        void stop();
        bool recording() const noexcept { return out_ != nullptr; }
        /// 이번 녹화에서 id 로 찾을 수 없어 적지 못한 동작 수.
        uint32_t skipped() const noexcept { return skipped_; }

    private:
        struct Binding {
            Root* root;
            String name;
        };
        /// 루트가 사람의 이벤트를 내기 앞에 부름.
        void observe(Root* root, const Element* target, const Event& event);
        Array<Binding> roots_;
        DriveRecording* out_ = nullptr;
        uint64_t time_ = 0;
        uint32_t skipped_ = 0;
        /// 마지막 레코드에 다음 값을 합쳐도 되는지(확정하면 거짓).
        bool mergeable_ = false;
    };

    class DriveReplay {
    public:
        enum class State : uint8_t { IDLE, PLAYING, WAITING, FINISHED, FAILED };

        DriveReplay() = default;
        DriveReplay(const DriveReplay&) = delete;
        DriveReplay& operator=(const DriveReplay&) = delete;

        /// 녹화의 루트 이름에 이 루트를 잇습니다(같은 이름이면 바꿈).
        void add(Root* root, StringView name);
        void remove(Root* root);
        /// 주면 여기에 넣은 루트는 Input::drive 로 조작합니다(nullptr 이면 안 씀).
        void setInput(Input* input) noexcept { input_ = input; }
        /// 한 동작이 될 때까지 기다리는 시간(기본 5초, 0 이면 기다리지 않음).
        void setTimeout(uint64_t ns) noexcept { timeout_ = ns; }
        /// 처음부터 재생합니다. 동작은 다음 update 부터. tag 는 나는 이벤트의 Event::driveTag.
        bool play(const DriveRecording& recording, uint32_t tag = 0);
        void update(uint64_t dtNs);
        void stop();
        State state() const noexcept { return state_; }
        /// 다음에 할(WAITING 이면 기다리는, FAILED 면 실패한) 레코드 번호.
        uint32_t index() const noexcept { return index_; }
        /// FAILED: 실패한 레코드 번호와 까닭. 아니면 0xFFFFFFFF·OK.
        uint32_t failedIndex() const noexcept { return state_ == State::FAILED ? index_ : 0xFFFFFFFFu; }
        DriveResult failedResult() const noexcept { return state_ == State::FAILED ? result_ : DriveResult::OK; }

    private:
        struct Binding {
            Root* root;
            String name;
        };
        Array<Binding> roots_;
        Input* input_ = nullptr;
        const DriveRecording* recording_ = nullptr;
        uint64_t timeout_ = 5000000000ull, time_ = 0, waited_ = 0;
        /// play·stop 마다 +1(핸들러가 바꿨는지 앎).
        uint32_t serial_ = 0;
        uint32_t index_ = 0, tag_ = 0;
        State state_ = State::IDLE;
        DriveResult result_ = DriveResult::OK;
        bool updating_ = false;
    };
}

#endif // YR_UI_DRIVE_RECORD_H_
