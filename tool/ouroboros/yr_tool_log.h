#ifndef YR_TOOL_LOG_H_
#define YR_TOOL_LOG_H_

// 로그 패널(spec-17 T1): yr_log 의 받는 쪽(setLogSink)으로 줄을 모아 툴 성분 log-list 에 보입니다.
//
// LogBuffer  받는 쪽. 어느 스레드의 줄이든 잠금 아래 쌓고, tick 스레드가 drain 으로 꺼냅니다. install 앞에 걸려 있던 받는 쪽도 이어 부릅니다.
// LogList    툴 성분 log-list(ui::Text 를 이음 — font·font-size·font-mode·text-color). 보이는 줄만 그리고, 수준마다 보이기를 켜고 끕니다.
//            줄은 앞에서부터 MAX_LINES 를 넘으면 버립니다. 스크롤은 줄 단위이고 맨 아래에 있으면 새 줄을 따라갑니다. 휠 눈금 하나 = 줄 셋.
//            자기 그림이라 스스로 자르지 않으므로 가로로 넘치는 글은 바깥 성분(clip)이 자릅니다(세로는 상자 안의 줄만 그림).
//   row-height  줄 높이(기본 18).   info-color·warning-color·failure-color  수준별 글 색(기본 text-color·#ffd060·#ff6060).

#include "../../src/core/yr_log.h"
#include "../../src/ui/yr_ui_components.h"

#include <cstdint>
#include "../../src/core/yr_mpsc_queue.h"
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_deque.h"
#include "../../src/core/yr_string.h"

namespace yr::tool {

    class LogBuffer {
    public:
        struct Line {
            LogLevel level;
            String text;
        };
        LogBuffer() = default;
        ~LogBuffer();
        LogBuffer(const LogBuffer&) = delete;
        LogBuffer& operator=(const LogBuffer&) = delete;
        /// 받는 쪽으로 겁니다(다른 스레드가 로그를 쓰기 전에).
        void install();
        /// 떼고 앞의 것을 되돌립니다. 소멸자도 부릅니다.
        void uninstall();
        /// 쌓인 줄을 out 끝에 옮깁니다(줄바꿈은 뗌).
        void drain(Array<Line>* out);

    private:
        static void sink(LogLevel level, const char* line, size_t length, void* user);
        MpscQueue<Line> pending_;   // 로그를 쓰는 아무 스레드가 넣고 툴 메인 스레드가 꺼냄
        LogSink previous_ = nullptr;
        void* previousUser_ = nullptr;
        bool installed_ = false;
    };

    class LogList : public ui::Text {
    public:
        static constexpr size_t MAX_LINES = 5000;
        /// 줄 하나를 끝에 더합니다(끝의 줄바꿈은 뗌).
        void append(LogLevel level, StringView text);
        void clearLines();
        void setShown(LogLevel level, bool shown);
        bool shown(LogLevel level) const noexcept;
        /// 모든 줄 / 거른 뒤 보이는 줄 수.
        size_t lineCount() const noexcept { return lines_.size(); }
        size_t shownCount() const noexcept { return shownSeq_.size(); }
        /// 보이는 줄 가운데 i 번째의 글(i < shownCount).
        StringView shownLine(size_t i) const;
        /// 맨 위에 보이는 줄 번호(거른 뒤), 맨 아래를 따라가는지.
        size_t topRow() const noexcept { return top_; }
        bool following() const noexcept { return follow_; }
        /// 맨 위 줄을 둡니다(0 ~ 마지막 update 의 놓기 기준 가장 큰 값으로 자름). 가장 큰 값이면 따라감.
        void setTopRow(size_t row);

    protected:
        void onPropertiesResolved() override;
        void measureContent(float availWidth, float availHeight, float* width, float* height) override;
        void drawContent(ui::DrawList* list) const override;
        bool onEvent(const ui::Event& event) override;

    private:
        struct Entry {
            LogLevel level;
            String text;
            mutable TextLayout layout;
            mutable float laidSize = -1, laidHeight = -1;
            mutable bool laidOk = false;
        };
        Deque<Entry, DequeLayout::CHUNKED> lines_;
        /// lines_[0] 의 차례 번호(버린 줄 수).
        uint64_t firstSeq_ = 0;
        /// 보이는 줄의 차례 번호.
        Deque<uint64_t> shownSeq_;
        bool show_[3] = { true, true, true };
        float rowHeight_ = 18;
        uint32_t colors_[3] = { 0xFFFFFFFFu, 0xFF60D0FFu, 0xFF6060FFu };
        bool hasInfoColor_ = false;
        size_t top_ = 0;
        bool follow_ = true;
    };
}

#endif // YR_TOOL_LOG_H_
