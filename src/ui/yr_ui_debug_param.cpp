#include "yr_ui_debug_param.h"

#include "../core/yr_debug_param.h"

#if YR_DEBUG_PARAM

#include <cmath>
#include <cstdio>

#include "../core/yr_array.h"
#include "../core/yr_log.h"
#include "../core/yr_unique_ptr.h"
#include "yr_ui_components.h"
#include "yr_ui_element.h"
#include "yr_ui_root.h"
#include "yr_ui_values.h"

namespace yr {

    namespace {
        /// 표 값 하나를 UI 가 견주는 꼴(수는 넷까지, 글은 따로).
        struct Snap {
            double v[4] = {};
            String s;
            bool operator==(const Snap& o) const { return v[0] == o.v[0] && v[1] == o.v[1] && v[2] == o.v[2] && v[3] == o.v[3] && s.view() == o.s.view(); }
            bool operator!=(const Snap& o) const { return !(*this == o); }
            Snap clone() const {
                Snap c;
                for (int i = 0; i < 4; ++i) { c.v[i] = v[i]; }
                c.s = s.clone();
                return c;
            }
        };

        /// 이 view 가 보낸 바꾸기가 반영되기를 기다리는 update 수(넘으면 표를 따름 — 표가 자르거나 무시한 경우).
        constexpr int PENDING_UPDATES = 3;
    }

    struct DebugParamView::Impl {
        struct Group;

        struct Leaf {
            Path key;
            size_t type = 0;
            UiHintKind kind = UiHintKind::DEFAULT;
            const detail::DebugParamDesc* desc = nullptr;
            const void* value = nullptr;
            ui::Element* row = nullptr;
            /// 값 성분(벡터는 칸마다, 색은 채널마다).
            ui::Element* widget[4] = {};
            uint32_t widgets = 0;
            /// 색 미리보기(panel)와 16진 줄(input).
            ui::Element* extra = nullptr;
            ui::Element* hex = nullptr;
            Snap shown;
            Snap requested;
            int pending = 0;
            /// 잠금(spec-27): 줄 아래 이유 글(text, 잠금이 없으면 숨김)과 지난번 보인 잠금의 꼴(같으면 성분을 건드리지 않음).
            ui::Element* reason = nullptr;
            String lockShown;
        };

        /// 자식 하나(잎 또는 묶음) — 몸 안의 차례대로.
        struct Item {
            UniquePtr<Leaf> leaf;
            UniquePtr<Group> group;
        };

        struct Group {
            Path path;
            bool open = false;
            bool built = false;
            ui::Element* box = nullptr;
            ui::Element* header = nullptr;
            ui::Element* body = nullptr;
            Array<Item> items;
            /// 지난번 자식 목록의 꼴(차례대로 이름·잎/묶음·유형·타입 — order 는 차례로만 보임). 다르면 몸을 다시 만듦.
            String signature;
        };

        ui::Element* container = nullptr;
        Group top;
        uint64_t revision = 0;
        Array<DebugParam::Child> scratch;

        // ---------------------------------------------------------------- 만들기

        /// 스타일이 주지 않은 속성만 코드 기본값으로.
        static void fallback(ui::Element* e, StringView name, StringView value) {
            bool found = false;
            e->property(name, &found);
            if (!found) { e->setProperty(name, value); }
        }

        static ui::Element* make(ui::Element* parent, StringView type, StringView cls) {
            ui::Element* e = parent->addChild(type);
            if (e) { e->addClass(cls); }
            return e;
        }

        /// 이름을 글로(text 성분은 "@" 로 시작하면 문자열 표 키로 보므로 "@@" 로).
        static String label(StringView name, StringView prefix = StringView()) {
            String s(prefix);
            if (s.empty() && !name.empty() && name[0] == '@') { s.append("@"); }
            s.append(name);
            return s;
        }

        static String signatureOf(const Array<DebugParam::Child>& cs) {
            String sig;
            for (const DebugParam::Child& c : cs) {
                sig.append(c.name);
                sig.pushBack('\x1F');
                sig.pushBack(c.group ? 'G' : 'L');
                if (!c.group) {
                    sig.append(String::number(unsigned(c.desc->kind)));
                    sig.pushBack(':');
                    sig.append(String::number(static_cast<unsigned long long>(c.desc->type)));
                }
                sig.pushBack('\x1E');
            }
            return sig;
        }

        void setHeaderText(Group& g) {
            static_cast<ui::Text*>(g.header)->setText(label(g.path.fileName(), g.open ? StringView("- ") : StringView("+ ")));
        }

        /// 묶음 g 의 자리(box·header·body)를 parent 아래에 만듭니다(몸은 펼칠 때).
        void makeGroup(ui::Element* parent, Group& g) {
            g.box = make(parent, "panel", "dp-group");
            fallback(g.box, "layout", "column");
            g.header = make(g.box, "button", "dp-group-header");
            g.header->setProperty("focusable", "true");
            setHeaderText(g);
            g.body = make(g.box, "panel", "dp-group-body");
            fallback(g.body, "layout", "column");
            fallback(g.body, "padding", "0 0 0 12");
            g.body->setProperty("visible", g.open ? "true" : "false");
            Group* gp = &g;
            g.header->setEventHandler([this, gp](ui::Element& self, const ui::Event& ev) {
                if (ev.type != ui::EventType::CLICK || ev.target != &self) { return false; }
                gp->open = !gp->open;
                setHeaderText(*gp);
                gp->body->setProperty("visible", gp->open ? "true" : "false");
                if (gp->open && !gp->built) { buildBody(*gp); }
                return true;
            });
        }

        /// 묶음 g 의 몸을 (다시) 만듭니다.
        void buildBody(Group& g) {
            // 있던 것을 버림(성분은 몸에서 빼고, 기록은 지움).
            while (g.body->childCount() > 0) { g.body->removeChild(g.body->child(g.body->childCount() - 1)); }
            g.items.clear();
            DebugParam::children(g.path, &scratch);
            Array<DebugParam::Child> cs = static_cast<Array<DebugParam::Child>&&>(scratch);
            scratch = Array<DebugParam::Child>();
            g.signature = signatureOf(cs);
            for (const DebugParam::Child& c : cs) {
                Item it;
                const Path childPath = g.path.empty() ? Path(c.name) : g.path.join(c.name);
                if (c.group) {
                    it.group = makeUnique<Group>();
                    it.group->path = childPath.clone();
                    makeGroup(g.body, *it.group);
                }
                else {
                    it.leaf = makeUnique<Leaf>();
                    Leaf& l = *it.leaf;
                    l.key = childPath.clone();
                    l.type = c.desc->type;
                    l.kind = c.desc->kind;
                    l.desc = c.desc;
                    l.value = c.value;
                    makeLeaf(g.body, l, c.name);
                    // 이유 줄은 그 줄 바로 다음 형제(잠금이 없으면 숨김 — 배치·그림에 들지 않음)
                    l.reason = make(g.body, "text", "dp-reason");
                    if (l.reason) { l.reason->setProperty("visible", "false"); }
                }
                g.items.pushBack(static_cast<Item&&>(it));
            }
            g.built = true;
        }

        void makeLeaf(ui::Element* parent, Leaf& l, StringView name) {
            // 색은 한 줄에 다 안 들어감(채널 넷·미리보기·16진) — 세로 묶음 안에 이름 줄, 채널 두 줄.
            ui::Element* color = nullptr;
            if (l.kind == UiHintKind::COLOR) {
                color = parent = make(parent, "panel", "dp-color");
                fallback(color, "layout", "column");
                fallback(color, "width", "fill");
            }
            l.row = make(parent, "panel", "dp-row");
            fallback(l.row, "layout", "row");
            fallback(l.row, "gap", "8");
            fallback(l.row, "align", "center");
            Leaf* lp = &l;
            if (l.kind == UiHintKind::TRIGGER) {
                ui::Element* b = make(l.row, "button", "dp-button");
                b->setProperty("focusable", "true");
                static_cast<ui::Text*>(b)->setText(label(name));
                b->setEventHandler([lp](ui::Element& self, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CLICK || ev.target != &self) { return false; }
                    DebugParam::requestTrigger(lp->key);
                    return true;
                });
                l.widget[0] = b;
                l.widgets = 1;
                return;
            }
            ui::Element* t = make(l.row, "text", "dp-label");
            static_cast<ui::Text*>(t)->setText(label(name));
            fallback(t, "width", "120");
            const Snap now = read(l);
            if (l.kind == UiHintKind::CHECK) {
                ui::Element* w = make(l.row, "check", "dp-check");
                w->setProperty("focusable", "true");
                fallback(w, "width", "18");
                fallback(w, "height", "18");
                l.widget[0] = w;
                l.widgets = 1;
            }
            else if (l.kind == UiHintKind::SLIDER) {
                ui::Element* w = make(l.row, "slider", "dp-slider");
                w->setProperty("focusable", "true");
                fallback(w, "width", "160");
                fallback(w, "height", "16");
                // Ranged: v[0] = val, v[1] = min, v[2] = max, v[3] = step
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%.9g", now.v[1]);
                w->setProperty("min", buf);
                std::snprintf(buf, sizeof(buf), "%.9g", now.v[2]);
                w->setProperty("max", buf);
                std::snprintf(buf, sizeof(buf), "%.9g", now.v[3]);
                w->setProperty("step", buf);
                l.widget[0] = w;
                l.widgets = 1;
            }
            else if (l.kind == UiHintKind::INPUT) {
                const uint32_t n = l.type == typeId<vec2>() ? 2 : l.type == typeId<vec3>() ? 3 : l.type == typeId<vec4>() ? 4 : 1;
                const bool integer = l.type == typeId<int32_t>() || l.type == typeId<uint32_t>() || (l.desc->ops->enumGet != nullptr);
                for (uint32_t i = 0; i < n; ++i) {
                    ui::Element* w = make(l.row, "number", "dp-number");
                    w->setProperty("focusable", "true");
                    fallback(w, "width", "64");
                    if (integer) {
                        w->setProperty("precision", "0");
                        w->setProperty("drag-step", "0.2");
                    }
                    if (l.type == typeId<uint32_t>()) { w->setProperty("min", "0"); }
                    l.widget[i] = w;
                }
                l.widgets = n;
            }
            else if (l.kind == UiHintKind::DROPDOWN) {
                ui::Dropdown* w = static_cast<ui::Dropdown*>(make(l.row, "dropdown", "dp-dropdown"));
                w->setProperty("focusable", "true");
                Array<String> names;
                for (uint32_t i = 0; i < l.desc->enumCount; ++i) {
                    names.pushBack(label(StringView(l.desc->enumNames[i].name, l.desc->enumNames[i].length)));
                }
                w->setOptions(names);
                l.widget[0] = w;
                l.widgets = 1;
            }
            else if (l.kind == UiHintKind::TEXT) {
                ui::Element* w = make(l.row, "input", "dp-input");
                w->setProperty("focusable", "true");
                fallback(w, "width", "160");
                l.widget[0] = w;
                l.widgets = 1;
            }
            else if (l.kind == UiHintKind::COLOR) {
                // 채널은 0~1 선형(표에 담기는 값, 소수 3 자리 — slider 기본), 값 글은 오른쪽 끝 칸(slider 기본). 한 줄에 둘씩, 너비는 줄을 나눠 가짐.
                const char* const channels[4] = { "dp-color-r", "dp-color-g", "dp-color-b", "dp-color-a" };
                ui::Element* pair = nullptr;
                for (uint32_t i = 0; i < 4; ++i) {
                    if (i % 2 == 0) {
                        pair = make(color, "panel", "dp-row");
                        fallback(pair, "layout", "row");
                        fallback(pair, "gap", "8");
                        fallback(pair, "align", "center");
                        fallback(pair, "width", "fill");
                    }
                    ui::Element* w = make(pair, "slider", "dp-slider");
                    w->addClass(channels[i]);
                    w->setProperty("focusable", "true");
                    w->setProperty("width", "fill");
                    fallback(w, "height", "16");
                    w->setProperty("min", "0");
                    w->setProperty("max", "1");
                    l.widget[i] = w;
                }
                l.widgets = 4;
                l.extra = make(l.row, "panel", "dp-color-preview");
                fallback(l.extra, "width", "24");
                fallback(l.extra, "height", "16");
                // 미리보기 옆 #RRGGBBAA(sRGB — 보이는 색과 맞음). 눌러 입력: Enter·포커스 잃음에 읽어 선형으로 네 채널에(못 읽으면 되돌림).
                l.hex = make(l.row, "input", "dp-color-hex");
                l.hex->setProperty("focusable", "true");
                fallback(l.hex, "width", "90");
                l.hex->setEventHandler([lp](ui::Element& self, const ui::Event& ev) {
                    if ((ev.type != ui::EventType::SUBMIT && ev.type != ui::EventType::BLUR) || ev.target != &self) { return false; }
                    float c[4];
                    const StringView t = static_cast<ui::TextField&>(self).text();
                    if ((t.size() == 7 || t.size() == 9) && ui::Values::parseColor(t, c)) {
                        Snap next = lp->pending > 0 ? lp->requested.clone() : lp->shown.clone();
                        for (int k = 0; k < 3; ++k) {
                            const double v = c[k];
                            next.v[k] = v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
                        }
                        next.v[3] = c[3];
                        send(*lp, next);
                    }
                    else {
                        // 못 읽으면 지금 값의 글로 되돌림: 보인 값 기록을 흐려 다음 update 가 다시 씀.
                        lp->shown.v[3] = -1.0;
                    }
                    return ev.type == ui::EventType::SUBMIT;
                });
            }
            else {
                YR_DEBUG_ALERT("DebugParamView: 모르는 UI 유형", unsigned(l.kind), l.key.view());
                return;
            }
            for (uint32_t i = 0; i < l.widgets; ++i) {
                const uint32_t channel = i;
                l.widget[i]->setEventHandler([lp, channel](ui::Element& self, const ui::Event& ev) {
                    if (ev.type != ui::EventType::CHANGE || ev.target != &self) { return false; }
                    Snap next = lp->pending > 0 ? lp->requested.clone() : lp->shown.clone();
                    if (lp->kind == UiHintKind::TEXT) { next.s = String(static_cast<ui::TextField&>(self).text()); }
                    else if (lp->kind == UiHintKind::DROPDOWN) {
                        const uint32_t idx = uint32_t(ev.value);
                        if (idx >= lp->desc->enumCount) { return true; }
                        next.v[0] = double(lp->desc->enumNames[idx].value);
                    }
                    else { next.v[channel] = double(ev.value); }
                    send(*lp, next);
                    return true;
                });
            }
            l.shown = now.clone();
            show(l, now);
        }

        // ---------------------------------------------------------------- 값 읽기·보내기·보이기

        /// 표 값 → Snap.
        static Snap read(const Leaf& l) {
            Snap s;
            const void* p = l.value;
            if (l.desc->ops->enumGet) { s.v[0] = double(l.desc->ops->enumGet(p)); }
            else if (l.type == typeId<bool>()) { s.v[0] = *static_cast<const bool*>(p) ? 1 : 0; }
            else if (l.type == typeId<int32_t>()) { s.v[0] = *static_cast<const int32_t*>(p); }
            else if (l.type == typeId<uint32_t>()) { s.v[0] = *static_cast<const uint32_t*>(p); }
            else if (l.type == typeId<float>()) { s.v[0] = *static_cast<const float*>(p); }
            else if (l.type == typeId<vec2>() || l.type == typeId<vec3>() || l.type == typeId<vec4>()) {
                const float* f = static_cast<const float*>(p);
                const int n = l.type == typeId<vec2>() ? 2 : l.type == typeId<vec3>() ? 3 : 4;
                for (int i = 0; i < n; ++i) { s.v[i] = f[i]; }
            }
            else if (l.type == typeId<String>()) { s.s = static_cast<const String*>(p)->clone(); }
            else if (l.type == typeId<Ranged<float>>()) {
                const Ranged<float>& r = *static_cast<const Ranged<float>*>(p);
                s.v[0] = r.val; s.v[1] = r.min; s.v[2] = r.max; s.v[3] = r.step;
            }
            else if (l.type == typeId<Ranged<int32_t>>()) {
                const Ranged<int32_t>& r = *static_cast<const Ranged<int32_t>*>(p);
                s.v[0] = r.val; s.v[1] = r.min; s.v[2] = r.max; s.v[3] = r.step;
            }
            else if (l.type == typeId<Ranged<uint32_t>>()) {
                const Ranged<uint32_t>& r = *static_cast<const Ranged<uint32_t>*>(p);
                s.v[0] = r.val; s.v[1] = r.min; s.v[2] = r.max; s.v[3] = r.step;
            }
            else if (l.type == typeId<UiTriggerValue>()) {}
            else { YR_DEBUG_ALERT("DebugParamView: 모르는 값 타입", l.key.view()); }
            return s;
        }

        /// Snap → 표의 바꾸기 줄.
        static void send(Leaf& l, const Snap& next) {
            if (l.desc->ops->enumGet) {
                alignas(8) unsigned char buf[16];
                if (l.desc->ops->size > sizeof(buf)) { return; }
                l.desc->ops->construct(buf, l.value);
                l.desc->ops->enumSet(buf, int64_t(std::llround(next.v[0])));
                DebugParam::requestValue(l.key, l.type, l.desc->ops, buf);
                l.desc->ops->destroy(buf);
            }
            else if (l.type == typeId<bool>()) { DebugParam::request<bool>(l.key, next.v[0] != 0); }
            else if (l.type == typeId<int32_t>()) { DebugParam::request<int32_t>(l.key, int32_t(std::llround(next.v[0]))); }
            else if (l.type == typeId<uint32_t>()) { DebugParam::request<uint32_t>(l.key, uint32_t(next.v[0] < 0 ? 0 : std::llround(next.v[0]))); }
            else if (l.type == typeId<float>()) { DebugParam::request<float>(l.key, float(next.v[0])); }
            else if (l.type == typeId<vec2>()) { DebugParam::request<vec2>(l.key, vec2(float(next.v[0]), float(next.v[1]))); }
            else if (l.type == typeId<vec3>()) { DebugParam::request<vec3>(l.key, vec3(float(next.v[0]), float(next.v[1]), float(next.v[2]))); }
            else if (l.type == typeId<vec4>()) { DebugParam::request<vec4>(l.key, vec4(float(next.v[0]), float(next.v[1]), float(next.v[2]), float(next.v[3]))); }
            else if (l.type == typeId<String>()) { DebugParam::request<String>(l.key, next.s); }
            else if (l.type == typeId<Ranged<float>>()) { DebugParam::request<Ranged<float>>(l.key, { 0, 0, float(next.v[0]), 0 }); }
            else if (l.type == typeId<Ranged<int32_t>>()) { DebugParam::request<Ranged<int32_t>>(l.key, { 0, 0, int32_t(std::llround(next.v[0])), 0 }); }
            else if (l.type == typeId<Ranged<uint32_t>>()) {
                DebugParam::request<Ranged<uint32_t>>(l.key, { 0, 0, uint32_t(next.v[0] < 0 ? 0 : std::llround(next.v[0])), 0 });
            }
            else {
                YR_DEBUG_ALERT("DebugParamView: 보낼 수 없는 값 타입", l.key.view());
                return;
            }
            // 표에 담길 정밀도로 맞춰 둠(정수·불은 반올림, 그 밖은 float) — 아니면 double 로 센 값(16진 색의 sRGB → 선형 등)이 표의
            // float 와 끝내 같지 않아 반영 기다림이 PENDING_UPDATES 를 다 채운 뒤에야 풀림.
            l.requested = next.clone();
            const bool integral = l.desc->ops->enumGet || l.type == typeId<bool>() || l.type == typeId<int32_t>() || l.type == typeId<uint32_t>() ||
                                  l.type == typeId<Ranged<int32_t>>() || l.type == typeId<Ranged<uint32_t>>();
            for (int i = 0; i < 4; ++i) {
                l.requested.v[i] = integral ? double(std::llround(next.v[i])) : double(float(next.v[i]));
            }
            if (l.type == typeId<bool>()) { l.requested.v[0] = next.v[0] != 0 ? 1 : 0; }
            l.pending = PENDING_UPDATES;
        }

        /// 선형 0~1 → sRGB 0~255.
        static unsigned srgb8(double c) {
            c = c < 0 ? 0 : c > 1 ? 1 : c;
            const double s = c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
            return unsigned(std::lround(s * 255.0));
        }

        /// 값을 성분에 보입니다(성분의 set* 는 CHANGE 를 내지 않음).
        static void show(Leaf& l, const Snap& s) {
            char buf[64];
            switch (l.kind) {
            case UiHintKind::CHECK: static_cast<ui::Check*>(l.widget[0])->setChecked(s.v[0] != 0); break;
            case UiHintKind::SLIDER: static_cast<ui::Slider*>(l.widget[0])->setValue(float(s.v[0])); break;
            case UiHintKind::INPUT:
                for (uint32_t i = 0; i < l.widgets; ++i) { static_cast<ui::NumberField*>(l.widget[i])->setValue(float(s.v[i])); }
                break;
            case UiHintKind::DROPDOWN:
                for (uint32_t i = 0; i < l.desc->enumCount; ++i) {
                    if (double(l.desc->enumNames[i].value) == s.v[0]) { static_cast<ui::Dropdown*>(l.widget[0])->setSelected(i); }
                }
                break;
            case UiHintKind::TEXT:
                if (static_cast<ui::TextField*>(l.widget[0])->text() != s.s.view()) { l.widget[0]->setProperty("text", s.s.view()); }
                break;
            case UiHintKind::COLOR:
                for (uint32_t i = 0; i < 4; ++i) { static_cast<ui::Slider*>(l.widget[i])->setValue(float(s.v[i])); }
                std::snprintf(buf, sizeof(buf), "#%02x%02x%02x%02x", srgb8(s.v[0]), srgb8(s.v[1]), srgb8(s.v[2]),
                              unsigned(std::lround((s.v[3] < 0 ? 0 : s.v[3] > 1 ? 1 : s.v[3]) * 255.0)));
                l.extra->setProperty("background", buf);
                // 16진 줄(대문자 #RRGGBBAA) — 입력 중(포커스)이면 건드리지 않음.
                std::snprintf(buf, sizeof(buf), "#%02X%02X%02X%02X", srgb8(s.v[0]), srgb8(s.v[1]), srgb8(s.v[2]),
                              unsigned(std::lround((s.v[3] < 0 ? 0 : s.v[3] > 1 ? 1 : s.v[3]) * 255.0)));
                if (l.hex->root() && l.hex->root()->focus() != l.hex && static_cast<ui::TextField*>(l.hex)->text() != StringView(buf)) {
                    l.hex->setProperty("text", buf);
                }
                break;
            case UiHintKind::TRIGGER: break;
            case UiHintKind::DEFAULT:
            default: YR_DEBUG_ALERT("DebugParamView: 보일 수 없는 UI 유형", unsigned(l.kind)); break;
            }
        }

        // ---------------------------------------------------------------- 맞추기

        /// 표가 바뀐 뒤: 만든 묶음마다 자식 꼴을 보고, 같으면 값 자리만 새로, 다르면 몸을 다시 만듭니다.
        void refresh(Group& g) {
            if (!g.built) { return; }
            DebugParam::children(g.path, &scratch);
            if (signatureOf(scratch) != g.signature.view()) {
                buildBody(g);
                return;
            }
            size_t at = 0;
            for (Item& it : g.items) {
                const DebugParam::Child& c = scratch[at++];
                if (it.leaf) {
                    it.leaf->desc = c.desc;
                    it.leaf->value = c.value;
                }
            }
            for (Item& it : g.items) {
                if (it.group) { refresh(*it.group); }
            }
        }

        /// 표의 잠금을 성분에: 통째 잠금은 값 성분(과 색 16진 줄)을 enabled="false", 값 하나 잠금은 드롭다운 항목을 끔, 이유는 줄 아래 글
        /// (통째 이유, 그다음 "이름: 이유" 를 "; " 로). 꼴이 지난번과 같으면 아무것도 건드리지 않습니다.
        void syncLock(Leaf& l) {
            if (!l.reason) { return; }
            StringView why;
            const bool whole = DebugParam::locked(l.key, &why);
            String sig;
            String text;
            sig.pushBack(whole ? 'L' : 'U');
            if (whole) {
                sig.append(why);
                text.append(why);
            }
            const bool options = l.kind == UiHintKind::DROPDOWN && l.desc->ops->enumGet;
            if (options) {
                for (uint32_t i = 0; i < l.desc->enumCount; ++i) {
                    StringView r;
                    const bool off = DebugParam::optionLocked(l.key, l.desc->enumNames[i].value, &r);
                    sig.pushBack(off ? '1' : '0');
                    if (!off) { continue; }
                    sig.append(r);
                    sig.pushBack(char(0x1F));
                    if (!text.empty()) { text.append("; "); }
                    text.append(StringView(l.desc->enumNames[i].name, l.desc->enumNames[i].length));
                    text.append(": ");
                    text.append(r);
                }
            }
            if (sig.view() == l.lockShown.view()) { return; }
            l.lockShown = static_cast<String&&>(sig);
            for (uint32_t i = 0; i < l.widgets; ++i) { l.widget[i]->setProperty("enabled", whole ? "false" : "true"); }
            if (l.hex) { l.hex->setProperty("enabled", whole ? "false" : "true"); }
            if (options) {
                ui::Dropdown* d = static_cast<ui::Dropdown*>(l.widget[0]);
                for (uint32_t i = 0; i < l.desc->enumCount; ++i) {
                    StringView r;
                    d->setOptionEnabled(i, !DebugParam::optionLocked(l.key, l.desc->enumNames[i].value, &r));
                }
            }
            if (text.empty()) { l.reason->setProperty("visible", "false"); }
            else {
                static_cast<ui::Text*>(l.reason)->setText(label(text));
                l.reason->setProperty("visible", "true");
            }
        }

        void sync(Group& g) {
            for (Item& it : g.items) {
                if (it.group) {
                    sync(*it.group);
                    continue;
                }
                Leaf& l = *it.leaf;
                syncLock(l);
                if (l.kind == UiHintKind::TRIGGER) { continue; }
                const Snap now = read(l);
                if (l.pending > 0) {
                    if (now == l.requested) { l.pending = 0; }
                    else if (--l.pending > 0) { continue; }
                }
                if (now != l.shown) {
                    l.shown = now.clone();
                    show(l, now);
                }
            }
        }
    };

    DebugParamView::DebugParamView() = default;

    DebugParamView::~DebugParamView() { detach(); }

    bool DebugParamView::attach(ui::Element* container) {
        detach();
        if (!container || !container->root()) {
            YR_DEBUG_ALERT("DebugParamView::attach: 루트에 든 그릇이 아님");
            return false;
        }
        Impl* impl = new Impl();
        impl->container = container;
        impl->top.open = true;
        impl->top.box = Impl::make(container, "panel", "dp-root");
        if (!impl->top.box) {
            delete impl;
            return false;
        }
        Impl::fallback(impl->top.box, "layout", "column");
        impl->top.body = impl->top.box;
        impl->revision = DebugParam::revision();
        impl->buildBody(impl->top);
        impl_ = impl;
        return true;
    }

    void DebugParamView::detach() {
        if (!impl_) { return; }
        impl_->container->removeChild(impl_->top.box);
        delete impl_;
        impl_ = nullptr;
    }

    void DebugParamView::update() {
        if (!impl_) { return; }
        const uint64_t rev = DebugParam::revision();
        if (rev != impl_->revision) {
            impl_->revision = rev;
            impl_->refresh(impl_->top);
        }
        impl_->sync(impl_->top);
    }

}

#else

namespace yr {
    DebugParamView::DebugParamView() = default;
    DebugParamView::~DebugParamView() = default;
    bool DebugParamView::attach(ui::Element*) { return false; }
    void DebugParamView::detach() {}
    void DebugParamView::update() {}
}

#endif
