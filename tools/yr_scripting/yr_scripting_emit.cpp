#include "yr_scripting_emit.h"

#include <cstdio>
#include <cstdlib>

namespace yrs {

    const char* const REAP_NAMES[4] = { "SwapPop", "MarkCompact", "MarkOnly", "Compact" };

    namespace {

        const char* const HEAD = "// 생성 파일(tools/yr_scripting, spec-37 JIa·JIb) - 손으로 고치지 마십시오.\n";

        /// 선언의 C++ 온 이름(::ns::Name).
        String qualified(const Unit& unit, const Decl& d) {
            const String& ns = unit.files[d.pos.file].ns;
            return ns.empty() ? String("::") + d.name.view() : String("::") + ns.view() + "::" + d.name.view();
        }

        /// 타입의 C++ 이름(힌트는 지움).
        String cppType(const Unit& unit, const TypeRef& t) {
            if (t.kind == TypeRef::Kind::ENUM || t.kind == TypeRef::Kind::STRUCT) { return qualified(unit, unit.decls[t.decl]); }
            if (t.kind == TypeRef::Kind::CPP) { return String("::") + t.cpp.view(); }
            if (t.kind == TypeRef::Kind::ASSET) { return String("::yr::AssetRef<::") + t.cpp.view() + ">"; }
            if (t.builtin == Builtin::BOOL || t.builtin == Builtin::INT32 || t.builtin == Builtin::UINT32 || t.builtin == Builtin::FLOAT) {
                return String(builtinName(t.builtin));
            }
            return String("::yr::") + builtinName(t.builtin);
        }

        /// 수 글 → float 글(1 → 1.0f, 0.5 → 0.5f, 1e3 → 1e3f).
        String floatText(const String& s) {
            bool dot = false;
            for (size_t k = 0; k < s.size(); ++k) { dot = dot || s[k] == '.' || s[k] == 'e' || s[k] == 'E'; }
            return dot ? s + "f" : s + ".0f";
        }

        /// enum 값 글(int32 밖이면 LL).
        String enumValueText(int64_t v) {
            String s = String::number(static_cast<long long>(v));
            if (v < INT32_MIN || v > INT32_MAX) { s += "LL"; }
            return s;
        }

        /// 멤버 초깃값(= ... 또는 { ... }).
        String initText(const Unit& unit, const Member& m) {
            const Init& in = m.init;
            const TypeRef& t = m.type;
            if (in.kind == Init::Kind::NONE) {
                if (t.kind == TypeRef::Kind::CPP || t.kind == TypeRef::Kind::ASSET) { return String("{}"); }
                if (t.kind == TypeRef::Kind::BUILTIN && t.builtin == Builtin::ENTITY) { return String("{ nullptr }"); }
                return String("{}");
            }
            if (in.kind == Init::Kind::IDENT) { return String("= ") + qualified(unit, unit.decls[t.decl]) + "::" + in.items[0].view(); }
            if (in.kind == Init::Kind::BOOL) { return String("= ") + in.items[0].view(); }
            if (in.kind == Init::Kind::STRING) { return String("= \"") + in.items[0].view() + "\""; }
            if (in.kind == Init::Kind::NUMBER) {
                if (t.builtin == Builtin::FLOAT) { return String("= ") + floatText(in.items[0]); }
                if (t.builtin == Builtin::UINT32) { return String("= ") + in.items[0].view() + "u"; }
                return String("= ") + in.items[0].view();
            }
            if (in.kind == Init::Kind::LIST) {
                String s = "{ ";
                for (size_t k = 0; k < in.items.size(); ++k) {
                    if (k) { s += ", "; }
                    s += floatText(in.items[k]).view();
                }
                return s + " }";
            }
            return String("{}");
        }

        /// 칸 기술의 힌트 값(UiSlider{ … } 꼴).
        String hintValue(const TypeRef& t) {
            if (t.hint == Hint::SLIDER) {
                return String("UiSlider{ ") + floatText(t.sliderMin).view() + ", " + floatText(t.sliderMax).view() + ", " +
                       floatText(t.sliderStep.empty() ? String("0") : t.sliderStep.clone()).view() + " }";
            }
            if (t.hint == Hint::INPUT) { return String("UiInput{}"); }
            if (t.hint == Hint::CHECK) { return String("UiCheck{}"); }
            if (t.hint == Hint::DROPDOWN) { return String("UiDropdown{}"); }
            if (t.hint == Hint::TEXT) { return String("UiText{}"); }
            if (t.hint == Hint::COLOR) { return String("UiColor{}"); }
            return String();
        }

        /// 배치 글(해시 재료). struct 칸은 안쪽까지 펼침.
        void layoutText(const Unit& unit, const Decl& d, String* out) {
            for (const Member& m : d.members) {
                const TypeRef& t = m.type;
                if (t.kind == TypeRef::Kind::STRUCT) {
                    const Decl& s = unit.decls[t.decl];
                    *out += "struct ";
                    *out += s.name.view();
                    *out += "{";
                    layoutText(unit, s, out);
                    *out += "}";
                }
                else if (t.kind == TypeRef::Kind::CPP || t.kind == TypeRef::Kind::ASSET) {
                    *out += t.kind == TypeRef::Kind::CPP ? "cpp " : "asset ";
                    *out += t.cpp.view();
                }
                else if (t.kind == TypeRef::Kind::ENUM) {
                    const Decl& e = unit.decls[t.decl];
                    *out += "enum ";
                    *out += e.name.view();
                    *out += ":";
                    *out += intTypeName(e.underlying);
                }
                else { *out += builtinName(t.builtin); }
                *out += " ";
                *out += m.name.view();
                *out += ";";
            }
        }

        /// 파일 f 가 기대는 다른 파일들(멤버·using 의 타입이 다른 파일의 선언).
        void fileDeps(const Unit& unit, uint32_t f, Array<uint32_t>* deps) {
            auto add = [&](const TypeRef& t) {
                if (t.kind != TypeRef::Kind::ENUM && t.kind != TypeRef::Kind::STRUCT) { return; }
                const uint32_t g = unit.decls[t.decl].pos.file;
                if (g == f) { return; }
                for (uint32_t x : *deps) {
                    if (x == g) { return; }
                }
                deps->pushBack(g);
            };
            for (const Decl& d : unit.decls) {
                if (d.pos.file != f) { continue; }
                for (const Member& m : d.members) { add(m.type); }
                for (const Alias& a : d.aliases) { add(a.type); }
            }
        }

        /// 파일 안 선언 차례: enum 먼저(적힌 순), 그다음 struct·부품을 값으로 기대는 것이 먼저 오게.
        void declOrder(const Unit& unit, uint32_t f, Array<uint32_t>* order) {
            for (uint32_t i = 0; i < unit.decls.size(); ++i) {
                if (unit.decls[i].pos.file == f && unit.decls[i].kind == Decl::Kind::ENUM) { order->pushBack(i); }
            }
            Array<uint8_t> done;
            done.resize(unit.decls.size(), uint8_t(0));
            struct Visit {
                const Unit& unit;
                uint32_t f;
                Array<uint8_t>& done;
                Array<uint32_t>* order;
                void operator()(uint32_t i) {
                    if (done[i]) { return; }
                    done[i] = 1;
                    for (const Member& m : unit.decls[i].members) {
                        if (m.type.kind == TypeRef::Kind::STRUCT && unit.decls[m.type.decl].pos.file == f) { (*this)(m.type.decl); }
                    }
                    for (const Alias& a : unit.decls[i].aliases) {
                        if (a.type.kind == TypeRef::Kind::STRUCT && unit.decls[a.type.decl].pos.file == f) { (*this)(a.type.decl); }
                    }
                    order->pushBack(i);
                }
            };
            Visit visit{ unit, f, done, order };
            for (uint32_t i = 0; i < unit.decls.size(); ++i) {
                if (unit.decls[i].pos.file == f && unit.decls[i].kind != Decl::Kind::ENUM) { visit(i); }
            }
        }

        /// 칸 기술 줄을 모읍니다. chain 은 멤버 포인터 사슬, names 는 [지금 이름 앞, 옛 이름 앞들…](끝에 '.' 포함, 0 번이 지금).
        void fieldLines(const Unit& unit, const Decl& d, const String& owner, const Array<String>& chain, const Array<String>& names,
                        String* out) {
            for (const Member& m : d.members) {
                if (m.transient) { continue; }
                Array<String> link = chain.clone();
                link.pushBack(String("&") + owner.view() + "::" + m.name.view());
                // 이 멤버까지의 이름들: 앞 × (지금·옛) — 0 번은 지금·지금
                Array<String> here;
                for (const String& p : names) {
                    here.pushBack(p + m.name.view());
                    for (const String& o : m.oldNames) { here.pushBack(p + o.view()); }
                }
                const TypeRef& t = m.type;
                if (t.kind == TypeRef::Kind::STRUCT) {
                    Array<String> prefixes;
                    for (const String& h : here) { prefixes.pushBack(h + "."); }
                    const Decl& s = unit.decls[t.decl];
                    fieldLines(unit, s, qualified(unit, s), link, prefixes, out);
                    continue;
                }
                const bool nested = link.size() > 1;
                const bool isEnum = t.kind == TypeRef::Kind::ENUM;
                String call = "            StageRegistry::";
                call += nested ? (isEnum ? "nestedEnumField<" : "nestedField<") : (isEnum ? "enumField<" : "field<");
                for (size_t k = 0; k < link.size(); ++k) {
                    if (k) { call += ", "; }
                    call += link[k].view();
                }
                // 꼬리표 타입은 field·enumField 만 템플릿 인자로(중첩은 값으로 추론)
                if (!nested && t.hint != Hint::NONE) {
                    const String hv = hintValue(t);
                    call += ", ";
                    call += hv.view().substr(0, hv.view().find('{'));
                }
                call += ">(\"";
                call += here[0].view();
                call += "\"";
                if (isEnum) {
                    call += ", { ";
                    const Decl& e = unit.decls[t.decl];
                    for (size_t k = 0; k < e.values.size(); ++k) {
                        if (k) { call += ", "; }
                        call += "{ \"";
                        call += e.values[k].name.view();
                        call += "\", ";
                        call += enumValueText(e.values[k].value).view();
                        call += " }";
                    }
                    call += " }";
                }
                if (t.hint != Hint::NONE) {
                    call += ", ";
                    call += hintValue(t).view();
                }
                if (here.size() > 1) {
                    call += ", { ";
                    for (size_t k = 1; k < here.size(); ++k) {
                        if (k > 1) { call += ", "; }
                        call += "\"";
                        call += here[k].view();
                        call += "\"";
                    }
                    call += " }";
                }
                call += "),\n";
                *out += call.view();
            }
        }

        const PartMeta* findMeta(const Array<PartMeta>& meta, const String& name) {
            for (const PartMeta& m : meta) {
                if (m.name == name.view()) { return &m; }
            }
            return nullptr;
        }

        String periodText(uint32_t ms) { return ms == PERIOD_NEVER ? String("::yr::NEVER") : String::number(ms) + "u"; }
    }

    bool fileOrder(const Unit& unit, Array<uint32_t>* order, Array<Diag>* diags) {
        const uint32_t n = uint32_t(unit.files.size());
        Array<uint8_t> state;   // 0 안 봄, 1 보는 중, 2 끝
        state.resize(n, uint8_t(0));
        bool ok = true;
        struct Visit {
            const Unit& unit;
            Array<uint8_t>& state;
            Array<uint32_t>* order;
            Array<Diag>* diags;
            bool& ok;
            void operator()(uint32_t f) {
                if (state[f] == 2) { return; }
                if (state[f] == 1) {
                    Diag d;
                    d.pos.file = f;
                    d.pos.line = 1;
                    d.pos.column = 1;
                    d.message = "파일끼리 서로의 타입을 기댑니다(헤더 순환 - 서로 쓰는 타입을 한 파일로 모으십시오)";
                    diags->pushBack(std::move(d));
                    ok = false;
                    return;
                }
                state[f] = 1;
                Array<uint32_t> deps;
                fileDeps(unit, f, &deps);
                for (uint32_t g : deps) { (*this)(g); }
                state[f] = 2;
                order->pushBack(f);
            }
        };
        Visit visit{ unit, state, order, diags, ok };
        for (uint32_t f = 0; f < n; ++f) { visit(f); }
        return ok;
    }

    uint64_t layoutHash(const Unit& unit, uint32_t decl) {
        String text;
        layoutText(unit, unit.decls[decl], &text);
        uint64_t h = 0xcbf29ce484222325ull;
        for (size_t k = 0; k < text.size(); ++k) {
            h ^= uint8_t(text[k]);
            h *= 0x100000001b3ull;
        }
        return h;
    }

    String emitFileHeader(const Unit& unit, uint32_t file, Array<PartMeta>* meta) {
        const SourceFile& src = unit.files[file];
        // 머리 지킴 이름: YRS_<원본 경로 대문자, 글자·숫자 밖은 _>_H_
        String guard = "YRS_";
        for (size_t k = 0; k < src.rel.size(); ++k) {
            const char c = src.rel[k];
            if (c >= 'a' && c <= 'z') { guard += char(c - 'a' + 'A'); }
            else if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) { guard += c; }
            else { guard += '_'; }
        }
        guard += "_H_";

        // 넣을 헤더: 쓰는 엔진 타입·Manager 특수화에 따라
        bool usesMath = false, usesString = false, usesEntity = false, hasSpecial = false, usesAsset = false;
        Array<String> cppHeaders;   // C++ 타입을 정의한 헤더(스텁이 알려 준 넣는 꼴)
        // 다른 굽기 단위의 struct 를 값으로 씀 → 그 배치 해시를 이 헤더를 만들 때 본 값과 맞대어 봄(낡은 헤더면 컴파일 오류 — JIb 경계 검사)
        Array<uint32_t> foreign;
        for (const Decl& d : unit.decls) {
            if (d.pos.file != file) { continue; }
            auto look = [&](const TypeRef& t) {
                if (t.kind == TypeRef::Kind::CPP || t.kind == TypeRef::Kind::ASSET) {
                    usesAsset = usesAsset || t.kind == TypeRef::Kind::ASSET;
                    bool seen = false;
                    for (const String& h : cppHeaders) { seen = seen || h == t.header.view(); }
                    if (!seen && !t.header.empty()) { cppHeaders.pushBack(t.header.clone()); }
                    return;
                }
                if (t.kind == TypeRef::Kind::STRUCT && unit.files[unit.decls[t.decl].pos.file].unit != unit.files[file].unit) {
                    bool seen = false;
                    for (uint32_t x : foreign) { seen = seen || x == t.decl; }
                    if (!seen) { foreign.pushBack(t.decl); }
                }
                if (t.kind != TypeRef::Kind::BUILTIN) { return; }
                usesMath = usesMath || t.builtin == Builtin::VEC2 || t.builtin == Builtin::VEC3 || t.builtin == Builtin::VEC4 || t.builtin == Builtin::QUAT;
                usesString = usesString || t.builtin == Builtin::STRING;
                usesEntity = usesEntity || t.builtin == Builtin::ENTITY;
            };
            for (const Member& m : d.members) { look(m.type); }
            for (const Alias& a : d.aliases) { look(a.type); }
            if (d.kind == Decl::Kind::PART) {
                const PartMeta* pm = findMeta(*meta, d.name);
                if (pm && (pm->periodMS != 0 || pm->priority != 0 || pm->reap != 1)) { hasSpecial = true; }
            }
        }

        String s = HEAD;
        s += "// 원본: ";
        s += src.rel.view();
        s += ".yrs\n#ifndef ";
        s += guard.view();
        s += "\n#define ";
        s += guard.view();
        s += "\n\n#include <cstdint>\n";
        if (usesEntity || hasSpecial) { s += "#include \"core/yr_generic_update.h\"\n"; }
        if (usesString) { s += "#include \"core/yr_string.h\"\n"; }
        if (usesMath) { s += "#include \"math/yr_math.h\"\n"; }
        if (usesAsset) { s += "#include \"core/yr_asset_manager.h\"\n"; }
        for (const String& h : cppHeaders) {
            s += "#include \"";
            s += h.view();
            s += "\"\n";
        }
        Array<uint32_t> deps;
        fileDeps(unit, file, &deps);
        for (uint32_t g : deps) {
            s += "#include \"";
            s += unit.files[g].rel.view();
            s += ".yrs.h\"\n";
        }
        // 등록 쪽 접근: 단위마다 HardPartsAccess<꼬리표> 특수화가 등록함(다른 단위의 struct 를 펼쳐도 private 칸에 닿게 — 꼬리표 템플릿 전체가 friend)
        s += "\nnamespace yr::game {\n    template<class UnitTag> struct HardPartsAccess;\n}\n\n";
        for (uint32_t i : foreign) {
            char hash[32];
            std::snprintf(hash, sizeof(hash), "0x%016llxull", static_cast<unsigned long long>(layoutHash(unit, i)));
            s += "static_assert(";
            s += qualified(unit, unit.decls[i]).view();
            s += "::YRS_LAYOUT_HASH == ";
            s += hash;
            s += ", \"굽기 단위 '";
            s += unit.buildUnits.empty() ? "" : unit.buildUnits[unit.files[unit.decls[i].pos.file].unit].name.view();
            s += "' 의 ";
            s += unit.decls[i].name.view();
            s += " 배치가 이 헤더를 만든 뒤 바뀌었습니다 - 이 단위를 다시 생성하십시오\");\n";
        }
        if (!foreign.empty()) { s += "\n"; }

        const bool hasNs = !src.ns.empty();
        const char* in = hasNs ? "    " : "";
        if (hasNs) {
            s += "namespace ";
            s += src.ns.view();
            s += " {\n\n";
        }
        Array<uint32_t> order;
        declOrder(unit, file, &order);
        for (uint32_t i : order) {
            const Decl& d = unit.decls[i];
            if (d.kind == Decl::Kind::ENUM) {
                s += in;
                s += "enum class ";
                s += d.name.view();
                if (d.underlying != IntType::NONE) {
                    s += " : ";
                    s += intTypeName(d.underlying);
                }
                s += " {";
                for (size_t k = 0; k < d.values.size(); ++k) {
                    s += k ? ", " : " ";
                    s += d.values[k].name.view();
                    s += " = ";
                    s += enumValueText(d.values[k].value).view();
                }
                s += " };\n\n";
                continue;
            }
            s += in;
            s += "struct ";
            s += d.name.view();
            s += d.kind == Decl::Kind::PART ? " {   // 부품\n" : " {\n";
            for (const Alias& a : d.aliases) {
                s += in;
                s += "    using ";
                s += a.name.view();
                s += " = ";
                s += cppType(unit, a.type).view();
                s += ";\n";
            }
            bool isPrivate = false;
            for (const Member& m : d.members) {
                if (m.isPrivate != isPrivate) {
                    s += in;
                    s += m.isPrivate ? "private:\n" : "public:\n";
                    isPrivate = m.isPrivate;
                }
                s += in;
                s += "    ";
                s += cppType(unit, m.type).view();
                s += " ";
                s += m.name.view();
                const String init = initText(unit, m);
                s += init[0] == '=' ? " " : "";
                s += init.view();
                s += ";\n";
            }
            if (isPrivate) {
                s += in;
                s += "public:\n";
            }
            char hash[32];
            std::snprintf(hash, sizeof(hash), "0x%016llxull", static_cast<unsigned long long>(layoutHash(unit, i)));
            s += in;
            s += "    static constexpr uint64_t YRS_LAYOUT_HASH = ";
            s += hash;
            s += ";\n";
            s += in;
            s += "    template<class UnitTag> friend struct ::yr::game::HardPartsAccess;\n";
            s += in;
            s += "};\n\n";
        }
        if (hasNs) { s += "}\n\n"; }

        // Manager 고르기 특수화: e.getComponent<Bob>() 가 등록과 같은 저장소(주기·priority·reap)로 가게
        for (uint32_t i : order) {
            const Decl& d = unit.decls[i];
            if (d.kind != Decl::Kind::PART) { continue; }
            PartMeta* pm = nullptr;
            for (PartMeta& m : *meta) {
                if (m.name == d.name.view()) { pm = &m; }
            }
            if (!pm) { continue; }
            pm->matched = true;
            if (pm->periodMS == 0 && pm->priority == 0 && pm->reap == 1) { continue; }
            const String q = qualified(unit, d);
            s += "namespace yr::detail {\n    template<> struct ManagerFor<";
            s += q.view();
            s += ", 0, 0, ::yr::Reap::MarkCompact, ::yr::Atomic::No> {\n        using type = ::yr::Manager<";
            s += q.view();
            s += ", ";
            s += periodText(pm->periodMS).view();
            s += ", ";
            s += String::number(pm->priority).view();
            s += ", ::yr::Reap::";
            s += REAP_NAMES[pm->reap];
            s += ", ::yr::Atomic::No>;\n    };\n}\n\n";
        }
        s += "#endif // ";
        s += guard.view();
        s += "\n";
        return s;
    }

    String emitUnitHeader(const Unit& unit, const Array<uint32_t>& order, StringView unitName, uint32_t buildUnit) {
        String guard = "YRS_UNIT_";
        for (char c : unitName) { guard += c >= 'a' && c <= 'z' ? char(c - 'a' + 'A') : c; }
        guard += "_H_";
        String s = HEAD;
        s += "// 굽기 단위 ";
        s += unitName;
        s += " 의 스크립트 타입·부품 전부(파일 헤더를 기대는 순서대로).\n#ifndef ";
        s += guard.view();
        s += "\n#define ";
        s += guard.view();
        s += "\n\n";
        for (uint32_t f : order) {
            if (buildUnit != ALL_UNITS && unit.files[f].unit != buildUnit) { continue; }
            s += "#include \"";
            s += unit.files[f].rel.view();
            s += ".yrs.h\"\n";
        }
        s += "\n#endif // ";
        s += guard.view();
        s += "\n";
        return s;
    }

    String emitRegistration(const Unit& unit, const Array<PartMeta>& meta, StringView unitName, StringView function, uint32_t buildUnit) {
        auto mine = [&](const Decl& d) { return buildUnit == ALL_UNITS || unit.files[d.pos.file].unit == buildUnit; };
        String s = HEAD;
        s += "// 굽는 스크립트 부품 등록(굽기 단위 ";
        s += unitName;
        s += ").\n#include \"core/yr_stage.h\"\n#include \"";
        s += unitName;
        s += ".yrs.h\"\n\nnamespace yr::game {\n";
        bool any = false;
        for (const Decl& d : unit.decls) { any = any || (d.kind == Decl::Kind::PART && mine(d)); }
        if (!any) {
            s += "    void ";
            s += function;
            s += "(StageRegistry&) {}\n}\n";
            return s;
        }
        const String tag = String("HardPartsUnit_") + unitName;
        s += "    struct ";
        s += tag.view();
        s += ";\n    template<> struct HardPartsAccess<";
        s += tag.view();
        s += "> {\n    static void run(StageRegistry& registry) {\n";
        for (const Decl& d : unit.decls) {
            if (d.kind != Decl::Kind::PART || !mine(d)) { continue; }
            const PartMeta* pm = findMeta(meta, d.name);
            const String q = qualified(unit, d);
            s += "        registry.registerPart<";
            s += q.view();
            s += ", ";
            s += periodText(pm ? pm->periodMS : 0).view();
            s += ", ";
            s += String::number(pm ? pm->priority : 0).view();
            s += ", Reap::";
            s += REAP_NAMES[pm ? pm->reap : 1];
            s += ">(\"";
            s += d.name.view();
            s += "\", {\n";
            Array<String> chain;
            Array<String> names;
            names.pushBack(String());
            fieldLines(unit, d, q, chain, names, &s);
            s += "        }, ";
            s += q.view();
            s += "::YRS_LAYOUT_HASH);\n";
        }
        s += "    }\n    };\n\n    void ";
        s += function;
        s += "(StageRegistry& registry) { HardPartsAccess<";
        s += tag.view();
        s += ">::run(registry); }\n}\n";
        return s;
    }
}
