#include "yr_tool_inspector.h"
#include "yr_tool_stage.h"

#include "../../src/core/yr_log.h"
#include "../../src/ui/yr_ui_components.h"
#include "../../src/ui/yr_ui_element.h"
#include "../../src/core/yr_json.h"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include "../../src/core/yr_shared_ptr.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_algorithm.h"

namespace yr::tool {

    namespace {
        constexpr float DEG = 3.14159265f / 180.0f;
        /// '@' 로 시작하는 글은 문자열 표 열쇠로 읽히므로 두 겹으로(보이는 글 그대로).
        String shown(StringView s) { return (!s.empty() && s[0] == '@') ? "@" + String(s) : String(s); }
    }

    void Inspector::bind(ui::Element* panel, StageDoc* doc) {
        panel_ = panel;
        doc_ = doc;
        scope_ = id_ = 0;
        assetFields_.clear();
    }

    void Inspector::show(uint64_t scope, uint64_t id) {
        scope_ = scope;
        id_ = id;
        rebuild();
    }

    void Inspector::rebuild() {
        if (!panel_ || !doc_) { return; }
        while (panel_->childCount() > 0) { panel_->removeChild(panel_->child(0)); }
        assetFields_.clear();
        panel_->setProperty("layout", "column");
        panel_->setProperty("gap", "4");
        Stage& stage = doc_->stage();
        const uint32_t slot = id_ ? stage.findId(scope_, id_) : Stage::NONE;
        if (!doc_->isOpen() || slot == Stage::NONE) {
            auto* t = dynamic_cast<ui::Text*>(panel_->addChild("text"));
            if (t) {
                t->setText(doc_->isOpen() ? "No selection" : "No stage");
                t->addClass("dim");   // 테마 색(스타일)
            }
            return;
        }
        const Stage::NodeView view = stage.nodeView(slot);
        const bool editable = view.editable();
        const uint64_t node = id_;
        auto row = [&](const char* label) {
            ui::Element* r = panel_->addChild("panel");
            r->setProperty("layout", "row");
            r->setProperty("width", "fill");
            r->setProperty("height", "22");
            r->setProperty("gap", "4");
            r->setProperty("align", "stretch");
            auto* l = dynamic_cast<ui::Text*>(r->addChild("text"));
            if (l) {
                l->setText(shown(label));
                l->setProperty("width", "96");
                l->setProperty("text-valign", "center");
                l->addClass("label");
            }
            return r;
        };
        auto input = [&](ui::Element* r, StringView value) {
            ui::Element* f = r->addChild("input");
            f->setProperty("width", "fill");
            f->setProperty("focusable", "true");
            f->setProperty("text", value);
            if (!editable) { f->setProperty("enabled", "false"); }
            return f;
        };

        // ---- 머리: 열쇠·번호·품기
        {
            ui::Element* r = row("key");
            ui::Element* key = input(r, view.key);
            if (editable) {
                const DeepCopyString old(view.key);
                key->setEventHandler([this, node, old](ui::Element& self, const ui::Event& ev) {
                    if (ev.type != ui::EventType::SUBMIT && ev.type != ui::EventType::BLUR) { return false; }
                    const String now(static_cast<ui::TextField&>(self).text());
                    if (now == old) { return false; }
                    auto c = makeUnique<SetKeyCommand>(node, old.clone(), now.clone());
                    if (c->apply(*doc_)) {
                        doc_->history().push(std::move(c));
                        if (onEdited) { onEdited(true); }
                    }
                    else if (onEdited) { onEdited(true); }   // 거절: 옛 열쇠로 다시 보임
                    return false;
                });
            }
            char hex[40];
            std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(view.id));
            ui::Element* ir = row("id");
            auto* it = dynamic_cast<ui::Text*>(ir->addChild("text"));
            if (it) {
                it->setText(String(hex) + (editable ? "" : view.expanded ? "  (model node, read only)" : "  (embedded, read only)"));
                it->setProperty("text-valign", "center");
            }
            if (!view.embed.empty()) {
                ui::Element* er = row("embed");
                ui::Element* embed = input(er, view.embed);
                if (editable) {
                    const DeepCopyString old(view.embed);
                    embed->setEventHandler([this, node, old](ui::Element& self, const ui::Event& ev) {
                        if (ev.type != ui::EventType::SUBMIT && ev.type != ui::EventType::BLUR) { return false; }
                        const String now(static_cast<ui::TextField&>(self).text());
                        Stage& s = doc_->stage();
                        const uint32_t at = s.findId(0, node);
                        if (now == old || now.empty() || at == Stage::NONE) { return false; }
                        // 품은 장을 바꾸면 옛 장의 덮어쓰기는 버림(새 장의 같은 이름 노드에 옛 값이 덮이지 않게)
                        const String before = s.write(doc_->registry(), at);
                        Json j = Json::parse(before.data(), before.size());
                        if (j.isDiscarded() || !j["nodes"].isArray() || j["nodes"].empty()) { return false; }
                        j["nodes"].at(0)["embed"] = now.cStr();
                        j["nodes"].at(0).erase("override");
                        auto c = makeUnique<ReplaceCommand>(node, "embed " + now, before.clone(), j.dump(2) + "\n");
                        if (c->apply(*doc_)) { doc_->history().push(std::move(c)); }
                        if (onEdited) { onEdited(true); }
                        return false;
                    });
                }
            }
        }

        // ---- 부품마다 칸
        const StageRegistry& reg = doc_->registry();
        Array<String> keyed;   // 노드 참조 드롭다운: 장 안 열쇠 있는 노드 경로
        CowArray<Pair<uint64_t, uint64_t>> keyedIds;   // 칸 핸들러들이 잡음(이벤트마다 핸들러가 복사됨 — 공유, spec-25 CW)
        for (uint32_t i = 0; i < stage.nodeSlots(); ++i) {
            const Stage::NodeView o = stage.nodeView(i);
            if (detail::EntityInternal::isEmpty(o.entity) || o.path.empty() || o.path[0] == '#' || o.id == 0) { continue; }
            keyed.emplaceBack(o.path);
            keyedIds.edit()->pushBack({ o.scope, o.id });
        }
        for (uint32_t k = 0; k < view.partCount; ++k) {
            const StageRegistry::Part* part = view.part(k);
            if (!part) { continue; }
            {
                ui::Element* head = panel_->addChild("panel");
                head->setProperty("layout", "row");
                head->setProperty("width", "fill");
                head->setProperty("height", "24");
                head->setProperty("gap", "6");
                head->setProperty("align", "stretch");
                head->addClass("bar");
                head->setProperty("padding", "0 6");
                auto* t = dynamic_cast<ui::Text*>(head->addChild("text"));
                if (t) {
                    t->setText(shown(part->name));
                    t->setProperty("width", "fill");
                    t->setProperty("text-valign", "center");
                }
                if (editable) {
                    auto* b = dynamic_cast<ui::Button*>(head->addChild("button"));
                    if (b) {
                        b->setText("Remove");
                        b->setProperty("focusable", "true");
                        b->setProperty("padding", "0 8");
                        b->setProperty("text-valign", "center");
                        b->addClass("btn");
                        const DeepCopyString name(part->name);
                        b->setEventHandler([this, node, name](ui::Element&, const ui::Event& ev) {
                            if (ev.type != ui::EventType::CLICK) { return false; }
                            Stage& s = doc_->stage();
                            const uint32_t at = s.findId(0, node);
                            if (at == Stage::NONE) { return false; }
                            const String before = s.write(doc_->registry(), at);
                            const uint32_t now = s.removePart(at, name, doc_->registry(), doc_->assets());
                            doc_->assignIds();
                            if (now == Stage::NONE) {
                                LOGWARN("[tool] remove part failed", name);
                                return true;
                            }
                            doc_->history().push(makeUnique<ReplaceCommand>(node, "removePart " + name, before.clone(), s.write(doc_->registry(), now)));
                            if (onEdited) { onEdited(true); }
                            return true;
                        });
                    }
                }
            }
            for (const StageFieldDesc& fd : part->fields) {
                ui::Element* r = row(fd.name.cStr());
                StageValue value;
                stage.getField(slot, part->name, fd.name, &value);
                const DeepCopyString partName(part->name), fieldName(fd.name);
                if (fd.type == StageFieldType::BOOL) {
                    auto* c = dynamic_cast<ui::Check*>(r->addChild("check"));
                    if (!c) { continue; }
                    c->setChecked(value.kind == StageValue::Kind::BOOL && value.flag);
                    c->setProperty("focusable", "true");
                    if (!editable) { c->setProperty("enabled", "false"); continue; }
                    c->setEventHandler([this, node, partName, fieldName](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CHANGE) { return false; }
                        Stage& s = doc_->stage();
                        StageValue before, after;
                        s.getField(s.findId(0, node), partName, fieldName, &before);
                        after.kind = StageValue::Kind::BOOL;
                        after.flag = ev.value != 0;
                        auto cmd = makeUnique<SetFieldCommand>(node, partName.clone(), fieldName.clone(), before, after);
                        if (cmd->apply(*doc_)) { doc_->history().push(std::move(cmd)); }
                        if (onEdited) { onEdited(false); }
                        return false;
                    });
                }
                else if (fd.type == StageFieldType::INT32 || fd.type == StageFieldType::UINT32 || fd.type == StageFieldType::FLOAT ||
                         fd.type == StageFieldType::VEC2 || fd.type == StageFieldType::VEC3 || fd.type == StageFieldType::VEC4 ||
                         fd.type == StageFieldType::QUAT) {
                    const bool integer = fd.type == StageFieldType::INT32 || fd.type == StageFieldType::UINT32;
                    const bool quatField = fd.type == StageFieldType::QUAT;
                    // 각도 칸(UiAngle — spec-53 J2D-3): 라디안 저장, 도로 보이고 받음
                    const bool angle = fd.type == StageFieldType::FLOAT && fd.hint.kind == UiHintKind::ANGLE;
                    const uint8_t n = fd.type == StageFieldType::VEC2 ? 2 : fd.type == StageFieldType::VEC3 ? 3 : quatField ? 3
                                    : fd.type == StageFieldType::VEC4 ? 4 : 1;
                    float shownValues[4] = { 0, 0, 0, 0 };
                    for (uint8_t c = 0; c < 4 && c < value.count; ++c) { shownValues[c] = float(value.numbers[c]); }
                    if (quatField) {
                        // 쿼터니언은 오일러(도, 요·피치·롤)로 보임
                        float yaw = 0, pitch = 0, roll = 0;
                        quat(shownValues[0], shownValues[1], shownValues[2], shownValues[3]).toEuler(&yaw, &pitch, &roll);
                        shownValues[0] = yaw / DEG;
                        shownValues[1] = pitch / DEG;
                        shownValues[2] = roll / DEG;
                    }
                    if (angle) { shownValues[0] /= DEG; }
                    const bool slider = n == 1 && fd.hint.kind == UiHintKind::SLIDER;
                    const bool color = fd.type == StageFieldType::VEC4 && fd.hint.kind == UiHintKind::COLOR;
                    // 칸 여럿의 성분(바뀌면 모두 읽어 값 하나로)
                    auto cells = makeShared<Array<ui::Element*>>();
                    ui::Element* swatch = nullptr;
                    for (uint8_t c = 0; c < n; ++c) {
                        ui::Element* e = r->addChild(slider ? "slider" : "number");
                        char buf[32];
                        e->setProperty("width", "fill");
                        e->setProperty("focusable", "true");
                        if (slider) {
                            std::snprintf(buf, sizeof(buf), "%g", double(fd.hint.min));
                            e->setProperty("min", buf);
                            std::snprintf(buf, sizeof(buf), "%g", double(fd.hint.max));
                            e->setProperty("max", buf);
                            std::snprintf(buf, sizeof(buf), "%g", double(fd.hint.step));
                            e->setProperty("step", buf);
                            if (auto* s = dynamic_cast<ui::Slider*>(e)) { s->setValue(shownValues[c]); }
                        }
                        else {
                            e->setProperty("precision", integer ? "0" : "3");
                            e->setProperty("drag-step", integer ? "1" : quatField || angle ? "0.5" : "0.01");
                            if (fd.type == StageFieldType::UINT32 || color) { e->setProperty("min", "0"); }
                            if (auto* nf = dynamic_cast<ui::NumberField*>(e)) { nf->setValue(shownValues[c]); }
                        }
                        if (!editable) { e->setProperty("enabled", "false"); }
                        cells->pushBack(e);
                    }
                    if (color) {
                        swatch = r->addChild("panel");
                        swatch->setProperty("width", "22");
                        char hex[16];
                        uint32_t px[4];
                        for (int c = 0; c < 4; ++c) {
                            const float v = yr::min(yr::max(shownValues[c], 0.0f), 1.0f);
                            const float srgb = c == 3 ? v : (v <= 0.0031308f ? v * 12.92f : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f);
                            px[c] = uint32_t(std::lround(srgb * 255.0f));
                        }
                        std::snprintf(hex, sizeof(hex), "#%02x%02x%02x%02x", px[0], px[1], px[2], px[3]);
                        swatch->setProperty("background", hex);
                    }
                    if (!editable) { continue; }
                    for (ui::Element* e : *cells) {
                        e->setEventHandler([this, node, partName, fieldName, cells, integer, quatField, slider, swatch, angle,
                                            type = fd.type](ui::Element&, const ui::Event& ev) {
                            if (ev.type != ui::EventType::CHANGE) { return false; }
                            Stage& s = doc_->stage();
                            StageValue before, after;
                            s.getField(s.findId(0, node), partName, fieldName, &before);
                            after.kind = StageValue::Kind::NUMBERS;
                            float v[4] = { 0, 0, 0, 0 };
                            for (size_t c = 0; c < cells->size(); ++c) {
                                if (slider) { v[c] = static_cast<ui::Slider*>((*cells)[c])->value(); }
                                else { v[c] = static_cast<ui::NumberField*>((*cells)[c])->value(); }
                                if (integer) { v[c] = std::round(v[c]); }
                            }
                            if (angle) { v[0] *= DEG; }
                            if (quatField) {
                                const quat q = quat::fromEuler(v[0] * DEG, v[1] * DEG, v[2] * DEG);
                                after.count = 4;
                                for (int c = 0; c < 4; ++c) { after.numbers[c] = double(q.entry[c]); }
                            }
                            else {
                                after.count = uint8_t(cells->size());
                                for (size_t c = 0; c < cells->size(); ++c) { after.numbers[c] = double(v[c]); }
                            }
                            if (type == StageFieldType::UINT32 && after.numbers[0] < 0) { after.numbers[0] = 0; }
                            auto cmd = makeUnique<SetFieldCommand>(node, partName.clone(), fieldName.clone(), before, after);
                            if (cmd->apply(*doc_)) { doc_->history().push(std::move(cmd), true); }   // 끌기는 앞 명령에 합침
                            if (swatch) {
                                char hex[16];
                                uint32_t px[4];
                                for (int c = 0; c < 4; ++c) {
                                    const float x = yr::min(yr::max(v[c], 0.0f), 1.0f);
                                    const float srgb = c == 3 ? x : (x <= 0.0031308f ? x * 12.92f : 1.055f * std::pow(x, 1.0f / 2.4f) - 0.055f);
                                    px[c] = uint32_t(std::lround(srgb * 255.0f));
                                }
                                std::snprintf(hex, sizeof(hex), "#%02x%02x%02x%02x", px[0], px[1], px[2], px[3]);
                                swatch->setProperty("background", hex);
                            }
                            if (onEdited) { onEdited(false); }
                            return false;
                        });
                    }
                }
                else if (fd.type == StageFieldType::FLOAT_ARRAY || fd.type == StageFieldType::VEC2_ARRAY ||
                         fd.type == StageFieldType::VEC4_ARRAY) {
                    // 배열 칸(spec-53 J2D-3): 원소마다 줄(수 칸 + 빼기), 머리 줄에 개수·더하기. 바꿀 때마다 칸 전체를 SetField 하나로
                    // (끌기는 앞 명령에 합침, 더하기·빼기는 따로 — 줄 수가 바뀌니 다시 그림)
                    const uint8_t w = fd.type == StageFieldType::FLOAT_ARRAY ? 1 : fd.type == StageFieldType::VEC2_ARRAY ? 2 : 4;
                    DeepCopyArray<double> flat;   // 핸들러들이 복사해 잡음
                    if (value.kind == StageValue::Kind::LIST && (value.count == w || value.list.empty())) {
                        for (const double x : value.list) { flat.pushBack(x); }
                    }
                    else if (value.kind == StageValue::Kind::NUMBERS && w == 1) {
                        for (uint8_t c = 0; c < value.count; ++c) { flat.pushBack(value.numbers[c]); }
                    }
                    const size_t elements = flat.size() / w;
                    auto* count = dynamic_cast<ui::Text*>(r->addChild("text"));
                    if (count) {
                        char buf[32];
                        std::snprintf(buf, sizeof(buf), "%zu item%s", elements, elements == 1 ? "" : "s");
                        count->setText(buf);
                        count->setProperty("width", "fill");
                        count->setProperty("text-valign", "center");
                    }
                    // 칸 전체 값을 바꾸는 명령(merge: 끌기)
                    auto commit = [this, node, partName, fieldName, w](const Array<double>& now, bool merge) {
                        Stage& s = doc_->stage();
                        StageValue before, after;
                        s.getField(s.findId(0, node), partName, fieldName, &before);
                        after.kind = StageValue::Kind::LIST;
                        after.count = now.empty() ? 0 : w;
                        for (const double x : now) { after.list.pushBack(x); }
                        auto cmd = makeUnique<SetFieldCommand>(node, partName.clone(), fieldName.clone(), before, after);
                        if (cmd->apply(*doc_)) { doc_->history().push(std::move(cmd), merge); }
                    };
                    if (editable) {
                        auto* add = dynamic_cast<ui::Button*>(r->addChild("button"));
                        if (add) {
                            add->setText("+");
                            add->setProperty("focusable", "true");
                            add->setProperty("width", "22");
                            add->addClass("btn");
                            // 새 원소는 끝 원소 복사(없으면 0)
                            add->setEventHandler([this, commit, flat, w](ui::Element&, const ui::Event& ev) {
                                if (ev.type != ui::EventType::CLICK) { return false; }
                                Array<double> now;
                                for (const double x : flat) { now.pushBack(x); }
                                for (uint8_t c = 0; c < w; ++c) { now.pushBack(flat.size() >= w ? flat[flat.size() - w + c] : 0.0); }
                                commit(now, false);
                                if (onEdited) { onEdited(true); }
                                return true;
                            });
                        }
                    }
                    auto cells = makeShared<Array<ui::Element*>>();   // 모든 원소의 수 칸(차례대로)
                    for (size_t k = 0; k < elements; ++k) {
                        char label[16];
                        std::snprintf(label, sizeof(label), "  [%zu]", k);
                        ui::Element* er = row(label);
                        for (uint8_t c = 0; c < w; ++c) {
                            ui::Element* e = er->addChild("number");
                            e->setProperty("width", "fill");
                            e->setProperty("focusable", "true");
                            e->setProperty("precision", "3");
                            e->setProperty("drag-step", "0.01");
                            if (auto* nf = dynamic_cast<ui::NumberField*>(e)) { nf->setValue(float(flat[k * w + c])); }
                            if (!editable) { e->setProperty("enabled", "false"); }
                            cells->pushBack(e);
                        }
                        if (!editable) { continue; }
                        auto* minus = dynamic_cast<ui::Button*>(er->addChild("button"));
                        if (!minus) { continue; }
                        minus->setText("-");
                        minus->setProperty("focusable", "true");
                        minus->setProperty("width", "22");
                        minus->addClass("btn");
                        minus->setEventHandler([this, commit, flat, w, k](ui::Element&, const ui::Event& ev) {
                            if (ev.type != ui::EventType::CLICK) { return false; }
                            Array<double> now;
                            for (size_t i = 0; i < flat.size(); ++i) {
                                if (i / w != k) { now.pushBack(flat[i]); }
                            }
                            commit(now, false);
                            if (onEdited) { onEdited(true); }
                            return true;
                        });
                    }
                    if (!editable) { continue; }
                    for (ui::Element* e : *cells) {
                        e->setEventHandler([this, commit, cells](ui::Element&, const ui::Event& ev) {
                            if (ev.type != ui::EventType::CHANGE) { return false; }
                            Array<double> now;
                            for (ui::Element* x : *cells) { now.pushBack(double(static_cast<ui::NumberField*>(x)->value())); }
                            commit(now, true);
                            if (onEdited) { onEdited(false); }
                            return false;
                        });
                    }
                }
                else if (fd.type == StageFieldType::STRING) {
                    ui::Element* f = input(r, value.text);
                    if (!editable) { continue; }
                    const DeepCopyString old(value.text);
                    f->setEventHandler([this, node, partName, fieldName, old](ui::Element& self, const ui::Event& ev) {
                        if (ev.type != ui::EventType::SUBMIT && ev.type != ui::EventType::BLUR) { return false; }
                        const String now(static_cast<ui::TextField&>(self).text());
                        Stage& s = doc_->stage();
                        StageValue before, after;
                        s.getField(s.findId(0, node), partName, fieldName, &before);
                        if (before.kind == StageValue::Kind::STRING && before.text == now) { return false; }
                        after.kind = StageValue::Kind::STRING;
                        after.text = now;
                        auto cmd = makeUnique<SetFieldCommand>(node, partName.clone(), fieldName.clone(), before, after);
                        if (cmd->apply(*doc_)) { doc_->history().push(std::move(cmd)); }
                        if (onEdited) { onEdited(false); }
                        return false;
                    });
                }
                else if (fd.type == StageFieldType::ENUM) {
                    auto* d = dynamic_cast<ui::Dropdown*>(r->addChild("dropdown"));
                    if (!d) { continue; }
                    Array<String> names;
                    uint32_t at = 0;
                    for (size_t e = 0; e < fd.enumNames.size(); ++e) {
                        names.pushBack(shown(fd.enumNames[e].name));
                        if (value.text == fd.enumNames[e].name) { at = uint32_t(e); }
                    }
                    d->setOptions(names);
                    d->setSelected(at);
                    d->setProperty("width", "fill");
                    d->setProperty("focusable", "true");
                    if (!editable) { d->setProperty("enabled", "false"); continue; }
                    const CowArray<StageEnumName> table(fd.enumNames.data(), fd.enumNames.size());   // 핸들러가 잡음(공유)
                    d->setEventHandler([this, node, partName, fieldName, table](ui::Element&, const ui::Event& ev) {
                        if (ev.type != ui::EventType::CHANGE || size_t(ev.value) >= table.size()) { return false; }
                        Stage& s = doc_->stage();
                        StageValue before, after;
                        s.getField(s.findId(0, node), partName, fieldName, &before);
                        after.kind = StageValue::Kind::STRING;
                        after.text = table[size_t(ev.value)].name;
                        auto cmd = makeUnique<SetFieldCommand>(node, partName.clone(), fieldName.clone(), before, after);
                        if (cmd->apply(*doc_)) { doc_->history().push(std::move(cmd)); }
                        if (onEdited) { onEdited(false); }
                        return false;
                    });
                }
                else if (fd.type == StageFieldType::NODE_REF) {
                    auto* d = dynamic_cast<ui::Dropdown*>(r->addChild("dropdown"));
                    if (!d) { continue; }
                    Array<String> names{ "(none)" };
                    uint32_t at = 0;
                    uint64_t beforeScope = 0, beforeId = 0;
                    for (size_t e = 0; e < keyed.size(); ++e) {
                        names.pushBack(shown(keyed[e]));
                        if (!value.text.empty() && value.text == keyed[e]) {
                            at = uint32_t(e + 1);
                            beforeScope = keyedIds[e].first;
                            beforeId = keyedIds[e].second;
                        }
                    }
                    d->setOptions(names);
                    d->setSelected(at);
                    d->setProperty("width", "fill");
                    d->setProperty("focusable", "true");
                    if (!editable) { d->setProperty("enabled", "false"); continue; }
                    d->setEventHandler([this, node, partName, fieldName, keyedIds, beforeScope, beforeId](ui::Element&, const ui::Event& ev) {
                        uint64_t scope = 0, id = 0;
                        if (ev.type == ui::EventType::CHANGE) {
                            const size_t i = size_t(ev.value);
                            if (i > keyedIds.size()) { return false; }
                            if (i > 0) {
                                scope = keyedIds[i - 1].first;
                                id = keyedIds[i - 1].second;
                            }
                        }
                        else if (ev.type == ui::EventType::DROP && ev.place == ui::DropPlace::NONE) {
                            // 트리에서 끌어다 놓기(P6): 열쇠 없는 노드는 참조할 수 없음
                            if (!nodeOfPayload || !nodeOfPayload(ev.payload, &scope, &id)) { return false; }
                            Stage& s = doc_->stage();
                            const uint32_t t = s.findId(scope, id);
                            const StringView path = t == Stage::NONE ? StringView() : s.nodeView(t).path;
                            if (path.empty() || path[0] == '#') {
                                LOGWARN("[tool] that node has no key: give it a key first to reference it");
                                return true;
                            }
                        }
                        else { return false; }
                        auto cmd = SetFieldCommand::reference(node, partName.clone(), fieldName.clone(), beforeScope, beforeId, scope, id);
                        if (cmd->apply(*doc_)) { doc_->history().push(std::move(cmd)); }
                        if (onEdited) { onEdited(true); }   // 드롭다운의 고른 것을 다시
                        return true;
                    });
                }
                else if (fd.type == StageFieldType::ASSET) {
                    ui::Element* f = input(r, value.text);
                    assetFields_.pushBack({ f, partName.clone(), fieldName.clone() });
                    auto* d = dynamic_cast<ui::Dropdown*>(r->addChild("dropdown"));
                    CowArray<String> files;   // 드롭다운 핸들러가 잡음(공유)
                    if (d) {
                        Array<String> listed = doc_->listFiles(nullptr);
                        Array<String> names{ "Pick" };
                        for (String& p : listed) {
                            names.pushBack(shown(p));
                            files.edit()->pushBack(std::move(p));
                        }
                        d->setOptions(names);
                        d->setSelected(0);
                        d->setProperty("width", "64");
                        d->setProperty("focusable", "true");
                        if (!editable) { d->setProperty("enabled", "false"); }
                    }
                    if (!editable) { continue; }
                    auto set = [this, node, partName, fieldName](const String& path) {
                        Stage& s = doc_->stage();
                        StageValue before, after;
                        s.getField(s.findId(0, node), partName, fieldName, &before);
                        if (before.kind == StageValue::Kind::STRING && before.text == path) { return; }
                        after.kind = StageValue::Kind::STRING;
                        after.text = path.clone();
                        auto cmd = makeUnique<SetFieldCommand>(node, partName.clone(), fieldName.clone(), before, after);
                        if (cmd->apply(*doc_)) { doc_->history().push(std::move(cmd)); }
                        if (onEdited) { onEdited(true); }   // 애셋 칸은 노드를 다시 놓음
                    };
                    f->setEventHandler([set](ui::Element& self, const ui::Event& ev) {
                        if (ev.type != ui::EventType::SUBMIT && ev.type != ui::EventType::BLUR) { return false; }
                        set(String(static_cast<ui::TextField&>(self).text()));
                        return false;
                    });
                    if (d) {
                        d->setEventHandler([set, files](ui::Element&, const ui::Event& ev) {
                            if (ev.type != ui::EventType::CHANGE || ev.value < 1 || size_t(ev.value) > files.size()) { return false; }
                            set(files[size_t(ev.value) - 1]);
                            return false;
                        });
                    }
                }
            }
        }

        // ---- 부품 더하기
        if (editable) {
            ui::Element* r = row("add part");
            auto* d = dynamic_cast<ui::Dropdown*>(r->addChild("dropdown"));
            if (!d) { return; }
            Array<String> names{ "Add part" };
            CowArray<String> parts;   // 핸들러가 잡음(공유)
            for (size_t i = 0; i < reg.partCount(); ++i) {
                const StageRegistry::Part* p = reg.partAt(i);
                if (p->get(p->context, view.entity)) { continue; }
                names.pushBack(shown(p->name));
                parts.edit()->pushBack(p->name.clone());
            }
            d->setOptions(names);
            d->setSelected(0);
            d->setProperty("width", "fill");
            d->setProperty("focusable", "true");
            d->setEventHandler([this, node, parts](ui::Element&, const ui::Event& ev) {
                if (ev.type != ui::EventType::CHANGE || ev.value < 1 || size_t(ev.value) > parts.size()) { return false; }
                const String& name = parts[size_t(ev.value) - 1];
                Stage& s = doc_->stage();
                const uint32_t at = s.findId(0, node);
                if (at == Stage::NONE) { return false; }
                const String before = s.write(doc_->registry(), at);
                const uint32_t now = s.addPart(at, name, doc_->registry(), doc_->assets());
                doc_->assignIds();
                if (now == Stage::NONE) {
                    LOGWARN("[tool] add part failed", name, "reason", unsigned(s.lastReason()));
                    return false;
                }
                doc_->history().push(makeUnique<ReplaceCommand>(node, "addPart " + name, before.clone(), s.write(doc_->registry(), now)));
                if (onEdited) { onEdited(true); }
                return false;
            });
        }
    }

    bool Inspector::dropFile(vec2 pos, const String& path) {
        for (const AssetField& a : assetFields_) {
            const ui::Rect& r = a.input->rect();
            if (!(pos.x >= r.x && pos.x < r.x + r.width && pos.y >= r.y && pos.y < r.y + r.height)) { continue; }
            if (!a.input->enabled()) { return true; }
            // assets 기준 상대 경로('/' 구분). 밖이면 거절.
            namespace fs = std::filesystem;
            std::error_code ec;
            const fs::path root = fs::weakly_canonical(fs::u8path(doc_->assetsDir().cStr()), ec);
            const fs::path file = fs::weakly_canonical(fs::u8path(path.cStr()), ec);
            const fs::path rel = file.lexically_relative(root);
            String relText(rel.generic_u8string().c_str());
            if (doc_->assetsDir().empty() || rel.empty() || relText.rfind("..", 0) == 0) {
                LOGWARN("[tool] dropped file is outside the project assets folder:", path);
                return true;
            }
            Stage& s = doc_->stage();
            StageValue before, after;
            s.getField(s.findId(0, id_), a.part, a.field, &before);
            after.kind = StageValue::Kind::STRING;
            after.text = std::move(relText);
            auto cmd = makeUnique<SetFieldCommand>(id_, a.part.clone(), a.field.clone(), before, after);
            if (cmd->apply(*doc_)) { doc_->history().push(std::move(cmd)); }
            if (onEdited) { onEdited(true); }
            return true;
        }
        return false;
    }
}
