// UI 조작의 녹화·재생(spec-66 UD2). 계약은 yr_ui_drive_record.h. 기초 성분의 onRecord 도 여기 있습니다(onDrive 는 yr_ui_drive.cpp).
#include "yr_ui_drive_record.h"
#include "yr_ui_root.h"
#if YR_UI_DRIVE
#include "yr_ui_components.h"
#include "yr_ui_input.h"
#include "../core/yr_json.h"
#include "../core/yr_log.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#endif

namespace yr::ui {

    DriveCommand DriveRecord::command() const {
        DriveCommand c;
        c.action = action;
        c.on = on;
        c.number = number;
        c.index = index;
        c.text = text.view();
        return c;
    }

    void DriveRecording::clear() {
        records.clear();
        lengthNs = 0;
    }

#if YR_UI_DRIVE

    namespace {
        /// DriveAction 차례의 저장 이름.
        const char* const ACTION_NAMES[] = { "press", "number", "checked", "select", "text", "submit", "collapsed", "close" };
        constexpr uint32_t ACTION_COUNT = uint32_t(sizeof(ACTION_NAMES) / sizeof(ACTION_NAMES[0]));

        /// 되읽으면 같은 float 이 되는 가장 짧은 십진수(0.3f 를 0.30000001192… 로 적지 않게).
        double shortest(float v) {
            char buf[32];
            for (int digits = 6; digits <= 9; ++digits) {
                std::snprintf(buf, sizeof(buf), "%.*g", digits, double(v));
                if (std::strtof(buf, nullptr) == v) { break; }
            }
            return std::strtod(buf, nullptr);
        }

        Json milliseconds(uint64_t ns) {
            if (ns % 1000000u == 0) { return Json(static_cast<unsigned long long>(ns / 1000000u)); }
            return Json(double(ns) / 1e6);
        }

        /// ms 수 → ns. 음수·유한하지 않은 것·2^53 ns(약 104 일, double 이 정확한 끝) 넘음은 거짓.
        bool nanoseconds(const Json* ms, uint64_t* out) {
            if (!ms || !ms->isNumber()) { return false; }
            const double ns = std::round(ms->asDouble() * 1e6);
            if (!(ns >= 0 && ns <= 9007199254740992.0)) { return false; }
            *out = uint64_t(ns);
            return true;
        }

        void assign(const Json& text, String* out) {
            size_t n = 0;
            const char* p = text.asString(&n);
            out->assign(p, n);
        }

        bool readRecord(const Json& j, DriveRecord* out) {
            if (!j.isObject() || !nanoseconds(j.find("t"), &out->timeNs)) { return false; }
            if (const Json* root = j.find("root")) {
                if (!root->isString()) { return false; }
                assign(*root, &out->root);
            }
            const Json* id = j.find("id");
            const Json* verb = j.find("do");
            const Json* value = j.find("value");
            if (!id || !id->isString() || !verb || !verb->isString()) { return false; }
            assign(*id, &out->id);
            String name;
            assign(*verb, &name);
            uint32_t a = 0;
            while (a < ACTION_COUNT && !(name == ACTION_NAMES[a])) { ++a; }
            if (a == ACTION_COUNT) { return false; }
            out->action = DriveAction(a);
            switch (out->action) {
                case DriveAction::SET_NUMBER:
                    if (!value || !value->isNumber()) { return false; }
                    out->number = value->asFloat();
                    return std::isfinite(out->number);
                case DriveAction::SELECT:
                    if (!value || !value->isUnsigned() || value->asUint64() > 0xFFFFFFFFull) { return false; }
                    out->index = uint32_t(value->asUint64());
                    return true;
                case DriveAction::SET_CHECKED:
                case DriveAction::SET_COLLAPSED:
                    if (!value || !value->isBool()) { return false; }
                    out->on = value->asBool();
                    return true;
                case DriveAction::SET_TEXT:
                    if (!value || !value->isString()) { return false; }
                    assign(*value, &out->text);
                    return true;
                case DriveAction::PRESS:
                case DriveAction::SUBMIT:
                case DriveAction::CLOSE: return true;
            }
            YR_DEBUG_ALERT("DriveRecording: unknown action");
            return false;
        }
    }

    String DriveRecording::save() const {
        String out("{ \"yermUiDrive\": 1, \"length\": ");
        out += milliseconds(lengthNs).dump();
        out += ", \"records\": [\n";
        for (size_t i = 0; i < records.size(); ++i) {
            const DriveRecord& r = records[i];
            Json j = Json::object();
            j["t"] = milliseconds(r.timeNs);
            if (!r.root.empty()) { j["root"] = Json(r.root.data(), r.root.size()); }
            j["id"] = Json(r.id.data(), r.id.size());
            j["do"] = Json(ACTION_NAMES[uint32_t(r.action)]);
            if (r.action == DriveAction::SET_NUMBER) { j["value"] = Json(shortest(r.number)); }
            else if (r.action == DriveAction::SELECT) { j["value"] = Json(r.index); }
            else if (r.action == DriveAction::SET_CHECKED || r.action == DriveAction::SET_COLLAPSED) { j["value"] = Json(r.on); }
            else if (r.action == DriveAction::SET_TEXT) { j["value"] = Json(r.text.data(), r.text.size()); }
            out += j.dump();
            out += i + 1 < records.size() ? ",\n" : "\n";
        }
        out += "]}\n";
        return out;
    }

    DriveRecording::LoadResult DriveRecording::load(StringView textu8, size_t* errorAt) {
        size_t at = 0;
        const Json j = Json::parse(textu8.data(), textu8.size(), true, &at);
        if (j.isDiscarded()) {
            if (errorAt) { *errorAt = at; }
            return LoadResult::SYNTAX;
        }
        const Json* version = j.find("yermUiDrive");
        const Json* list = j.find("records");
        uint64_t length = 0;
        if (!version || !version->isUnsigned() || version->asUint64() != 1 || !list || !list->isArray()) { return LoadResult::FORMAT; }
        if (j.contains("length") && !nanoseconds(j.find("length"), &length)) { return LoadResult::FORMAT; }
        Array<DriveRecord> read;
        read.reserve(list->size());
        uint64_t last = 0;
        for (size_t i = 0; i < list->size(); ++i) {
            DriveRecord r;
            if (!readRecord(list->at(i), &r) || r.timeNs < last) {
                if (errorAt) { *errorAt = i; }
                return LoadResult::RECORD;
            }
            last = r.timeNs;
            read.pushBack(std::move(r));
        }
        records = std::move(read);
        lengthNs = length > last ? length : last;
        return LoadResult::OK;
    }

    // ---- 녹화 ----

    DriveRecorder::~DriveRecorder() {
        for (Binding& b : roots_) { b.root->recorder_ = nullptr; }
    }

    bool DriveRecorder::add(Root* root, StringView name) {
        if (!root || root->recorder_) { return false; }
        for (const Binding& b : roots_) {
            if (b.name == name) { return false; }
        }
        roots_.pushBack(Binding{ root, String(name) });
        root->recorder_ = this;
        return true;
    }

    void DriveRecorder::remove(Root* root) {
        for (size_t i = 0; i < roots_.size(); ++i) {
            if (roots_[i].root != root) { continue; }
            root->recorder_ = nullptr;
            roots_.erase(roots_.begin() + ptrdiff_t(i));
            return;
        }
    }

    bool DriveRecorder::start(DriveRecording* out) {
        stop();
        if (!out) { return false; }
        out->clear();
        out_ = out;
        time_ = 0;
        skipped_ = 0;
        mergeable_ = false;
        return true;
    }

    void DriveRecorder::update(uint64_t dtNs) {
        if (out_) { time_ += dtNs; }
    }

    void DriveRecorder::stop() {
        if (!out_) { return; }
        out_->lengthNs = time_;
        out_ = nullptr;
    }

    void DriveRecorder::observe(Root* root, const Element* target, const Event& event) {
        if (!out_) { return; }
        DriveCommand c;
        if (!target->onRecord(event, &c)) { return; }
        for (const Element* e = target; e; e = e->parent()) {
            bool found = false;
            if (e->property("record", &found) == "false") { return; }
        }
        if (target->id().empty() || root->find(target->id()) != target) {
            // 성분이 스스로 만든 부품(탭 단추·목록 항목)이 한 것은 바깥 성분의 이벤트로 적힙니다.
            if (target->part_) { return; }
            if (skipped_++ == 0) { LOGWARN("[ui] drive recording: element without a unique id, not recorded:", target->id()); }
            return;
        }
        StringView name;
        for (const Binding& b : roots_) {
            if (b.root == root) { name = b.name.view(); }
        }
        const bool number = c.action == DriveAction::SET_NUMBER;
        DriveRecord* r = nullptr;
        if (mergeable_ && !out_->records.empty() && (number || c.action == DriveAction::SET_TEXT)) {
            DriveRecord& last = out_->records.back();
            const bool same = last.action == c.action && last.id == target->id() && last.root == name;
            if (same && (!number || last.timeNs == time_ || dynamic_cast<const NumberField*>(target))) { r = &last; }
        }
        if (!r) {
            out_->records.pushBack(DriveRecord{});
            r = &out_->records.back();
            r->root.assign(name);
            r->id.assign(target->id());
            r->action = c.action;
        }
        r->timeNs = time_;
        r->on = c.on;
        r->number = c.number;
        r->index = c.index;
        r->text.assign(c.text);
        mergeable_ = event.type != EventType::SUBMIT;
    }

    // ---- 재생 ----

    void DriveReplay::add(Root* root, StringView name) {
        if (!root) { return; }
        for (Binding& b : roots_) {
            if (b.name == name) {
                b.root = root;
                return;
            }
        }
        roots_.pushBack(Binding{ root, String(name) });
    }

    void DriveReplay::remove(Root* root) {
        for (size_t i = roots_.size(); i-- > 0;) {
            if (roots_[i].root == root) { roots_.erase(roots_.begin() + ptrdiff_t(i)); }
        }
    }

    bool DriveReplay::play(const DriveRecording& recording, uint32_t tag) {
        ++serial_;
        recording_ = &recording;
        tag_ = tag;
        time_ = waited_ = 0;
        index_ = 0;
        result_ = DriveResult::OK;
        state_ = State::PLAYING;
        return true;
    }

    void DriveReplay::stop() {
        ++serial_;
        recording_ = nullptr;
        state_ = State::IDLE;
    }

    void DriveReplay::update(uint64_t dtNs) {
        if (updating_ || (state_ != State::PLAYING && state_ != State::WAITING)) { return; }
        updating_ = true;
        const uint32_t serial = serial_;
        while (index_ < recording_->records.size() && recording_->records[index_].timeNs <= time_) {
            const DriveRecord& r = recording_->records[index_];
            Root* root = nullptr;
            for (const Binding& b : roots_) {
                if (b.name == r.root) { root = b.root; }
            }
            Element* e = root ? root->find(r.id) : nullptr;
            DriveResult result = DriveResult::NOT_FOUND;
            if (!driveEnabled()) { result = DriveResult::TURNED_OFF; }
            else if (e) {
                const DriveCommand c = r.command();
                if (input_) { result = input_->drive(e, c, tag_); }
                // Input 에 넣지 않은 루트(렌더 타깃에 그리는 것)는 루트에 바로.
                if (result == DriveResult::NOT_FOUND) { result = root->drive(e, c, tag_); }
            }
            if (serial != serial_) {   // 핸들러가 멈추거나 새로 시작함
                updating_ = false;
                return;
            }
            if (result == DriveResult::OK) {
                ++index_;
                waited_ = 0;
                state_ = State::PLAYING;
                continue;
            }
            const bool hopeless = result == DriveResult::NOT_BUILT || result == DriveResult::TURNED_OFF || result == DriveResult::UNSUPPORTED
                || result == DriveResult::BAD_VALUE;
            if (hopeless || waited_ >= timeout_) {
                result_ = result;
                state_ = State::FAILED;
            }
            else {
                waited_ += dtNs;
                state_ = State::WAITING;
            }
            updating_ = false;
            return;
        }
        time_ += dtNs;
        if (index_ == recording_->records.size() && time_ >= recording_->lengthNs) { state_ = State::FINISHED; }
        updating_ = false;
    }

    // ---- 기초 성분: 이벤트 → 동작 ----

    bool Button::onRecord(const Event& event, DriveCommand* command) const {
        if (event.type != EventType::CLICK) { return false; }
        *command = DriveCommand::press();
        return true;
    }

    bool Check::onRecord(const Event& event, DriveCommand* command) const {
        if (event.type != EventType::CHANGE) { return false; }
        *command = DriveCommand::setChecked(checked_);
        return true;
    }

    bool Slider::onRecord(const Event& event, DriveCommand* command) const {
        if (event.type != EventType::CHANGE) { return false; }
        *command = DriveCommand::setNumber(value_);
        return true;
    }

    bool NumberField::onRecord(const Event& event, DriveCommand* command) const {
        if (event.type != EventType::CHANGE && event.type != EventType::SUBMIT) { return false; }
        *command = DriveCommand::setNumber(value_);
        return true;
    }

    bool Dropdown::onRecord(const Event& event, DriveCommand* command) const {
        if (event.type != EventType::CHANGE) { return false; }
        *command = DriveCommand::select(uint32_t(selected_));
        return true;
    }

    bool TabGroup::onRecord(const Event& event, DriveCommand* command) const {
        if (event.type != EventType::CHANGE) { return false; }
        *command = DriveCommand::select(uint32_t(selected_));
        return true;
    }

    bool TreeView::onRecord(const Event& event, DriveCommand* command) const {
        if (event.type != EventType::CHANGE || selected_ == NONE) { return false; }
        *command = DriveCommand::select(selected_);
        return true;
    }

    bool ContextMenu::onRecord(const Event& event, DriveCommand* command) const {
        if (event.type != EventType::CHANGE) { return false; }
        *command = DriveCommand::select(uint32_t(event.value));
        return true;
    }

    bool TextField::onRecord(const Event& event, DriveCommand* command) const {
        if (event.type != EventType::CHANGE && event.type != EventType::SUBMIT) { return false; }
        *command = event.type == EventType::CHANGE ? DriveCommand::setText(text()) : DriveCommand::submit();
        return true;
    }

    bool TextArea::onRecord(const Event& event, DriveCommand* command) const {
        if (event.type != EventType::CHANGE) { return false; }
        *command = DriveCommand::setText(text());
        return true;
    }

    bool FloatingWindow::onRecord(const Event& event, DriveCommand* command) const {
        // CHANGE 는 옮기기·크기 바꾸기에서도 납니다(적지 않음).
        if (event.type == EventType::CHANGE && collapsing_) { *command = DriveCommand::setCollapsed(collapsed_); }
        else if (event.type == EventType::CLOSE) { *command = DriveCommand::close(); }
        else { return false; }
        return true;
    }

#else

    String DriveRecording::save() const { return String(); }
    DriveRecording::LoadResult DriveRecording::load(StringView, size_t*) { return LoadResult::NOT_BUILT; }
    DriveRecorder::~DriveRecorder() = default;
    bool DriveRecorder::add(Root*, StringView) { return false; }
    void DriveRecorder::remove(Root*) {}
    bool DriveRecorder::start(DriveRecording*) { return false; }
    void DriveRecorder::update(uint64_t) {}
    void DriveRecorder::stop() {}
    void DriveRecorder::observe(Root*, const Element*, const Event&) {}
    void DriveReplay::add(Root*, StringView) {}
    void DriveReplay::remove(Root*) {}
    bool DriveReplay::play(const DriveRecording&, uint32_t) { return false; }
    void DriveReplay::update(uint64_t) {}
    void DriveReplay::stop() {}

#endif
}
