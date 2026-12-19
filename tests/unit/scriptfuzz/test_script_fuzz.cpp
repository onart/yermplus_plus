// 퍼징(spec-51 JR6c) 단위 시험. tests/unit/scriptfuzz/build.bat 이 MSVC 로 직접 빌드합니다.
// 자체 생성기(씨앗 고정 — 같은 씨앗·같은 차례면 같은 입력)로 시간 상한까지 돌리며 대상 넷을 고릅니다:
//   ① 원본 변이: 말뭉치(tests/unit/scriptdiff/units/diff/*.yrs, 일곱 파일을 한 단위로)의 한 파일을 바이트·낱말 단위로 망가뜨림
//      (뒤집기·지우기·끼우기·겹치기·자르기·다른 파일 조각 끼우기·낱말 끼우기). 컴파일러가 받든 막든 죽지 않아야 함.
//   ② 문법 생성: 대개 컴파일되는 원본(부품·함수·식·흐름·핸들·엔티티 조작·0 나누기·끝없는 루프·바닥 없는 재귀)을 만들어 실음.
//   ①②가 실리면 장(노드 둘, 노드마다 Transform + 단위의 부품 모두)에 놓고 모드 상한(작게)으로 몇 프레임 돌림.
//      판정: 죽지 않음(ASan 포함), 장을 내린 뒤 단위 메모리 0.
//   ③ 원본 묶음 바이트: 말뭉치 묶음(서명 없음·시험 키로 서명)을 망가뜨려 ScriptBundle::read. 읽혔고 바이트가 바뀌었으면 시험 키로
//      verify 가 false 여야 함(위조 없음). 서명 없는 묶음이 읽히면 그 원본을 ①처럼 실어 돌림.
//   ④ 기기 캐시 바이트: 말뭉치를 컴파일해 saveCache 한 바이트를 망가뜨려 ScriptModule::load.
//      체크섬 그대로면 바뀐 바이트는 모두 false 여야 함. 체크섬을 다시 맞춘 바이트(일부러 고친 캐시 — 막는다고 약속하지 않음)는
//      load 가 죽지만 않으면 됨(실행은 안 함 — 캐시는 기기 안 원본에서 지은 것만 믿음, yr_script_vm.h save·load 설명).
// 환경 변수: YR_FUZZ_SECONDS(기본 60) · YR_FUZZ_SEED(기본 1) · YR_FUZZ_ONE=<차례>(그 차례 하나만) · YR_FUZZ_TRACE(차례마다 찍음) ·
//   YR_FUZZ_DUMP(YR_FUZZ_ONE 과 함께 — 입력 원본을 찍음). 죽으면 YR_FUZZ_TRACE 로 다시 돌려 차례를 찾고 YR_FUZZ_ONE 으로 되풀이.
// 엔진 API 는 실제 gen 표(core·time·math·log·scene)와 기록 모듈 probe(아무것도 안 하는 손 표).

#include "../../../src/script/yr_script_runtime.h"
#include "../../../src/script/yr_script_bundle.h"
#include "../../../src/scene/yr_stage_scene.h"
#include "../../../src/core/yr_update.h"
#include "../../../src/core/yr_log.h"
#include "../../../src/core/yr_time.h"
#include "../../../src/math/yr_random.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

using namespace yr;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
static uint64_t g_iter = 0;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::fprintf(stderr, "FAIL %s:%d (iteration %llu): %s\n", __FILE__, __LINE__, (unsigned long long)g_iter, #__VA_ARGS__); std::fflush(stderr); if (g_stopFirst) { std::_Exit(1); } } } while (0)

// 시험 줄은 stderr 에 씀: 엔진 로그(컴파일 진단·위반의 부름 자취)는 플랫폼 출력 stdout 으로 수없이 나와 build.bat 이 버림(>nul).
// 받는 쪽은 걸지 않아도 되지만 FAILURE 줄을 더 세고 싶을 때 쓸 자리로 둠.
static void sink(LogLevel, const char*, size_t, void*) {}

// ---------------------------------------------------------------- 기록 모듈 probe(아무것도 안 함)

namespace probe {
    int64_t calls = 0;
    void i32(int32_t, int32_t) { ++calls; }
    void u32(int32_t, uint32_t) { ++calls; }
    void f32(int32_t, float) { ++calls; }
    const ScriptApiFunction FUNCTIONS[] = {
        { "", "probe::i32", "void (int32_t, int32_t)", scriptapi::Thunk<&i32>::get(), 0 },
        { "", "probe::u32", "void (int32_t, uint32_t)", scriptapi::Thunk<&u32>::get(), 0 },
        { "", "probe::f32", "void (int32_t, float)", scriptapi::Thunk<&f32>::get(), 0 },
    };
    const ScriptApiModule MODULE = { "probe", nullptr, 0, nullptr, 0, FUNCTIONS, 3 };
}

namespace yr {
    extern const ScriptApiModule YRS_API_core;
    extern const ScriptApiModule YRS_API_time;
    extern const ScriptApiModule YRS_API_math;
    extern const ScriptApiModule YRS_API_log;
    extern const ScriptApiModule YRS_API_scene;
}
static const ScriptApiModule* const MODULES[] = { &YRS_API_core, &YRS_API_time, &YRS_API_math, &YRS_API_log, &YRS_API_scene, &probe::MODULE };
static constexpr uint32_t MODULE_COUNT = uint32_t(sizeof(MODULES) / sizeof(MODULES[0]));

// ---------------------------------------------------------------- 시험 머티리얼(GPU 없이 — registerParts 의 형식)

struct TestMaterial : Material {};

namespace yr {
    template<> struct AssetLoader<TestMaterial> {
        static constexpr AssetType TYPE = AssetType::MATERIAL;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = String;
        static bool dependencies(const Array<uint8_t>&, Array<AssetId>*, uint32_t*) { return true; }
        static bool decode(Array<uint8_t>&&, Staged*, uint32_t*) { return true; }
        template<bool MT> static bool create(Staged&&, const detail::AssetDepsOf<MT>&, TestMaterial*, uint32_t*) { return true; }
    };
}

// ---------------------------------------------------------------- 말뭉치

static const char* const CORPUS_NAMES[] = { "arith.yrs", "bob.yrs", "flow.yrs", "life.yrs", "orbit.yrs", "strs.yrs", "vecs.yrs" };
static constexpr uint32_t CORPUS_COUNT = uint32_t(sizeof(CORPUS_NAMES) / sizeof(CORPUS_NAMES[0]));
static String g_corpus[CORPUS_COUNT];

static bool readFile(const String& path, String* out) {
    FILE* f = std::fopen(path.cStr(), "rb");
    if (!f) { return false; }
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) { *out += StringView(buf, n); }
    std::fclose(f);
    return true;
}

/// 낱말 끼우기에 쓰는 조각(언어의 열쇠말·연산자·자주 나오는 꼴).
static const char* const TOKENS[] = {
    "{", "}", "(", ")", ";", ",", ".", "<", ">", "=", "==", "!=", "&&", "||", "!", "+", "-", "*", "/", "%", "<<", ">>", "&", "|", "^",
    "+=", "-=", "++", "--", "&", "::", "\"", "'", "/*", "*/", "//", "\n", " ", "0", "-1", "2147483647", "-2147483648", "1e38", "0.5",
    "namespace", "use", "part", "struct", "enum", "if", "else", "while", "for", "return", "break", "continue", "auto", "true", "false",
    "int32_t", "uint32_t", "uint8_t", "float", "bool", "vec3", "vec4", "quat", "String", "Entity", "void", "self", "clone", "update",
    "onReady", "onDestroy", "getComponent<", "addComponent<", "removeComponent<", "destroy()", "yr::", "math", "scene", "probe",
    "Arith", "Life", "Late", "Flow", "yr::StageTransform", "int32_t& r = ", "nullptr", "\xff", "\xc3", "\0",
};
static constexpr uint32_t TOKEN_COUNT = uint32_t(sizeof(TOKENS) / sizeof(TOKENS[0]));

/// 글 s 를 한 번 망가뜨림.
static void mutateText(Rng& rng, String* s) {
    const uint32_t n = uint32_t(s->size());
    const uint32_t at = n ? rng.below(n + 1) : 0;
    String out;
    switch (rng.below(8)) {
    case 0: {   // 바이트 뒤집기
        out = s->clone();
        if (n) { out.data()[rng.below(n)] ^= char(1u << rng.below(8)); }
        break;
    }
    case 1: {   // 구간 지우기
        const uint32_t len = rng.below(1 + (n - at < 64 ? n - at : 64));
        out = String(s->view().substr(0, at)) + s->view().substr(at + len);
        break;
    }
    case 2: {   // 낱말 끼우기
        const char* t = TOKENS[rng.below(TOKEN_COUNT)];
        const size_t tl = t[0] ? std::strlen(t) : 1;
        out = String(s->view().substr(0, at)) + StringView(t, tl) + s->view().substr(at);
        break;
    }
    case 3: {   // 구간 겹치기(같은 글 조각 되풀이)
        const uint32_t len = rng.below(1 + (n - at < 200 ? n - at : 200));
        out = String(s->view().substr(0, at + len)) + s->view().substr(at);
        break;
    }
    case 4: {   // 자르기
        out = String(s->view().substr(0, at));
        break;
    }
    case 5: {   // 다른 말뭉치 조각 끼우기
        const String& o = g_corpus[rng.below(CORPUS_COUNT)];
        const uint32_t on = uint32_t(o.size());
        const uint32_t from = on ? rng.below(on) : 0;
        const uint32_t len = rng.below(1 + (on - from < 300 ? on - from : 300));
        out = String(s->view().substr(0, at)) + o.view().substr(from, len) + s->view().substr(at);
        break;
    }
    case 6: {   // 아무 바이트 끼우기
        const char c = char(rng.below(256));
        out = String(s->view().substr(0, at)) + StringView(&c, 1) + s->view().substr(at);
        break;
    }
    default: {   // 숫자 바꾸기(가장 가까운 숫자 자리를 큰·작은 값으로)
        out = s->clone();
        for (uint32_t i = at; i < n; i++) {
            if (out.data()[i] >= '0' && out.data()[i] <= '9') {
                static const char* const NUMS[] = { "0", "2147483647", "4294967295", "99999999999", "1e39", "-0", "65536" };
                out = String(out.view().substr(0, i)) + NUMS[rng.below(7)] + out.view().substr(i + 1);
                break;
            }
        }
        break;
    }
    }
    *s = static_cast<String&&>(out);
}

// ---------------------------------------------------------------- 문법 생성

/// 생성 중인 원본의 칸·지역 변수(이름과 타입 번호).
enum GenType : uint32_t { G_INT, G_FLOAT, G_BOOL, G_VEC3, G_STRING, G_TYPE_COUNT };
static const char* const GEN_TYPE_NAMES[] = { "int32_t", "float", "bool", "vec3", "String" };

struct GenVar {
    String name;
    uint32_t type;
    bool readOnly = false;   // 인자(읽기 빌림 — 대입 못 함)
};

struct GenPart {
    String name;
    Array<GenVar> fields;
    bool other = false;   // Entity other 칸(장이 다른 노드를 넣음)
};

struct Gen {
    Rng* rng;
    String out;
    Array<GenVar> vars;         // 보이는 이름(칸 + 지역), 블록을 나가면 크기를 되돌림
    Array<GenPart> parts;
    uint32_t functions = 0;     // 지금까지 만든 함수 f0..(int32_t fK(int32_t a, float b))
    uint32_t serial = 0;
    bool inPart = false;
    bool inLoop = false;
    const GenPart* part = nullptr;

    uint32_t pick(uint32_t n) { return rng->below(n); }
    String fresh(const char* p) { return String(p) + String::number(int(serial++)); }

    /// 타입 t 인 보이는 이름 하나(없으면 빈 글).
    const GenVar* varOf(uint32_t t) {
        uint32_t count = 0;
        for (const GenVar& v : vars) { count += v.type == t ? 1 : 0; }
        if (!count) { return nullptr; }
        uint32_t k = pick(count);
        for (const GenVar& v : vars) {
            if (v.type == t && k-- == 0) { return &v; }
        }
        return nullptr;
    }

    void expr(uint32_t t, int depth) {
        const bool leaf = depth <= 0 || pick(3) == 0;
        if (t == G_INT) {
            const GenVar* v = varOf(G_INT);
            if (leaf) {
                static const char* const LITS[] = { "0", "1", "2", "3", "7", "-1", "100", "2147483647", "-2147483647" };
                if (v && pick(2)) { out += v->name.view(); } else { out += LITS[pick(9)]; }
                return;
            }
            switch (pick(5)) {
            case 0: case 1: {
                static const char* const OPS[] = { " + ", " - ", " * ", " / ", " % ", " & ", " | ", " ^ ", " << ", " >> " };
                out += "("; expr(G_INT, depth - 1); out += OPS[pick(10)]; expr(G_INT, depth - 1); out += ")";
                return;
            }
            case 2: out += "-("; expr(G_INT, depth - 1); out += ")"; return;
            case 3:
                if (functions) {
                    out += "f"; out += String::number(int(pick(functions))); out += "(";
                    expr(G_INT, depth - 1); out += ", "; expr(G_FLOAT, depth - 1); out += ")";
                    return;
                }
                out += "1";
                return;
            default:
                if (inPart && pick(2)) { out += "n"; return; }   // 부품마다 int32_t n 칸
                out += "2";
                return;
            }
        }
        if (t == G_FLOAT) {
            const GenVar* v = varOf(G_FLOAT);
            if (leaf) {
                static const char* const LITS[] = { "0", "0.5", "1", "-2.5", "1e30", "3.25", "0.001" };
                if (v && pick(2)) { out += v->name.view(); } else { out += LITS[pick(7)]; }
                return;
            }
            switch (pick(5)) {
            case 0: case 1: {
                static const char* const OPS[] = { " + ", " - ", " * ", " / " };
                out += "("; expr(G_FLOAT, depth - 1); out += OPS[pick(4)]; expr(G_FLOAT, depth - 1); out += ")";
                return;
            }
            case 2: {
                static const char* const FNS[] = { "float(yr::sin(", "float(yr::cos(", "float(yr::sqrt(" };   // 일반 함수라 타입을 밝힘
                out += FNS[pick(3)]; expr(G_FLOAT, depth - 1); out += "))";
                return;
            }
            case 3: out += "("; expr(G_VEC3, depth - 1); out += pick(2) ? ").length()" : ").x"; return;
            default: out += "("; expr(G_VEC3, depth - 1); out += ").dot("; expr(G_VEC3, depth - 1); out += ")"; return;
            }
        }
        if (t == G_BOOL) {
            const GenVar* v = varOf(G_BOOL);
            if (leaf) {
                if (v && pick(2)) { out += v->name.view(); } else { out += pick(2) ? "true" : "false"; }
                return;
            }
            switch (pick(4)) {
            case 0: {
                static const char* const OPS[] = { " < ", " <= ", " > ", " >= ", " == ", " != " };
                out += "("; expr(G_INT, depth - 1); out += OPS[pick(6)]; expr(G_INT, depth - 1); out += ")";
                return;
            }
            case 1: out += "("; expr(G_FLOAT, depth - 1); out += pick(2) ? " < " : " >= "; expr(G_FLOAT, depth - 1); out += ")"; return;
            case 2: out += "("; expr(G_BOOL, depth - 1); out += pick(2) ? " && " : " || "; expr(G_BOOL, depth - 1); out += ")"; return;
            default: out += "!("; expr(G_BOOL, depth - 1); out += ")"; return;
            }
        }
        if (t == G_VEC3) {
            const GenVar* v = varOf(G_VEC3);
            if (leaf) {
                if (v && pick(2)) { out += v->name.view(); return; }
                out += "vec3("; expr(G_FLOAT, 0); out += ", "; expr(G_FLOAT, 0); out += ", "; expr(G_FLOAT, 0); out += ")";
                return;
            }
            switch (pick(4)) {
            case 0: out += "("; expr(G_VEC3, depth - 1); out += pick(2) ? " + " : " - "; expr(G_VEC3, depth - 1); out += ")"; return;
            case 1: out += "("; expr(G_VEC3, depth - 1); out += " * "; expr(G_FLOAT, depth - 1); out += ")"; return;
            case 2: out += "("; expr(G_VEC3, depth - 1); out += ").cross("; expr(G_VEC3, depth - 1); out += ")"; return;
            default: out += "("; expr(G_VEC3, depth - 1); out += ").normal()"; return;
            }
        }
        // String: 옮김이 막혀 있어 글 상수나 clone 만
        const GenVar* v = varOf(G_STRING);
        if (v && pick(2)) { out += "clone("; out += v->name.view(); out += ")"; } else { out += pick(2) ? "\"ab\"" : "\"\""; }
    }

    void indent(int level) { for (int i = 0; i < level; i++) { out += "    "; } }

    void block(int level, int depth) {
        out += "{\n";
        const size_t mark = vars.size();
        const uint32_t n = 1 + pick(4);
        for (uint32_t i = 0; i < n; i++) { stmt(level + 1, depth); }
        while (vars.size() > mark) { vars.popBack(); }
        indent(level); out += "}";
    }

    void stmt(int level, int depth) {
        indent(level);
        const uint32_t k = depth <= 0 ? pick(5) : pick(14);
        switch (k) {
        case 0: case 1: {   // 선언
            const uint32_t t = pick(G_TYPE_COUNT);
            const String name = fresh("v");
            out += GEN_TYPE_NAMES[t]; out += " "; out += name.view(); out += " = "; expr(t, 2); out += ";\n";
            vars.pushBack(GenVar{ name.clone(), t });
            return;
        }
        case 2: {   // 대입·복합 대입
            const uint32_t t = pick(G_TYPE_COUNT);
            const GenVar* v = varOf(t);
            if (v && v->readOnly) { v = nullptr; }
            if (!v) { out += "probe::i32(1, "; expr(G_INT, 2); out += ");\n"; return; }
            out += v->name.view();
            if (t == G_INT) { static const char* const OPS[] = { " = ", " += ", " -= ", " *= " }; out += OPS[pick(4)]; }
            else if (t == G_STRING && pick(2)) { out += " += "; }
            else { out += " = "; }
            expr(t, 2); out += ";\n";
            return;
        }
        case 3: out += "probe::i32("; out += String::number(int(pick(100))).view(); out += ", "; expr(G_INT, 3); out += ");\n"; return;
        case 4: out += "probe::f32("; out += String::number(int(pick(100))).view(); out += ", "; expr(G_FLOAT, 3); out += ");\n"; return;
        case 5: case 6: {   // if / else
            out += "if ("; expr(G_BOOL, 2); out += ") "; block(level, depth - 1);
            if (pick(2)) { out += " else "; block(level, depth - 1); }
            out += "\n";
            return;
        }
        case 7: {   // for(대개 짧게, 가끔 길게 — 단계 상한)
            const String i = fresh("i");
            static const char* const BOUNDS[] = { "3", "10", "40", "1000000" };
            out += "for (int32_t "; out += i.view(); out += " = 0; "; out += i.view(); out += " < "; out += BOUNDS[pick(4)];
            out += "; "; out += i.view(); out += "++) ";
            vars.pushBack(GenVar{ i.clone(), G_INT });
            const bool was = inLoop; inLoop = true;
            block(level, depth - 1);
            inLoop = was;
            vars.popBack();
            out += "\n";
            return;
        }
        case 8: {   // while(지킴이 셈 — 가끔 지킴이 없이)
            const String c = fresh("w");
            out += "int32_t "; out += c.view(); out += " = 0;\n";
            indent(level);
            out += "while ("; expr(G_BOOL, 1); out += pick(4) ? " && " : " || "; out += c.view(); out += " < 20) ";
            const bool was = inLoop; inLoop = true;
            out += "{\n"; indent(level + 1); out += c.view(); out += "++;\n";
            const size_t mark = vars.size();
            stmt(level + 1, depth - 1);
            while (vars.size() > mark) { vars.popBack(); }
            indent(level); out += "}\n";
            inLoop = was;
            return;
        }
        case 9:
            if (inLoop) { out += pick(2) ? "break;\n" : "continue;\n"; return; }
            out += "probe::u32(2, 3);\n";
            return;
        case 10: case 11: {   // 부품 핸들(가끔 지키지 않고 — null 접근)
            if (!inPart || parts.empty()) { out += "probe::i32(3, "; expr(G_INT, 2); out += ");\n"; return; }
            const GenPart& p = parts[pick(uint32_t(parts.size()))];
            const char* ent = part && part->other && pick(2) ? "other" : "self";
            const String h = fresh("h");
            out += "auto "; out += h.view(); out += " = "; out += ent; out += ".getComponent<"; out += p.name.view(); out += ">();\n";
            indent(level);
            const bool guard = pick(4) != 0;
            if (guard) { out += "if ("; out += h.view(); out += ") { "; }
            out += h.view(); out += ".n += "; expr(G_INT, 1); out += ";";
            out += guard ? " }\n" : "\n";
            return;
        }
        case 12: {   // 엔티티 조작
            if (!inPart || parts.empty()) { out += "probe::i32(4, 0);\n"; return; }
            const GenPart& p = parts[pick(uint32_t(parts.size()))];
            const char* ent = part && part->other && pick(2) ? "other" : "self";
            switch (pick(5)) {
            case 0: case 1: out += ent; out += ".addComponent<"; out += p.name.view(); out += ">();\n"; return;
            case 2: out += ent; out += ".removeComponent<"; out += p.name.view(); out += ">();\n"; return;
            case 3: {
                const String t = fresh("t");
                out += "auto "; out += t.view(); out += " = "; out += ent; out += ".getComponent<yr::StageTransform>();\n";
                indent(level); out += "if ("; out += t.view(); out += ") { "; out += t.view(); out += ".transform.setLocalPosition(";
                expr(G_VEC3, 1); out += "); }\n";
                return;
            }
            default:
                if (pick(8) == 0) { out += ent; out += ".destroy();\n"; return; }
                out += "probe::i32(5, 1);\n";
                return;
            }
        }
        default: {   // 함수 부름
            if (!functions) { out += "probe::i32(6, "; expr(G_INT, 2); out += ");\n"; return; }
            out += "probe::i32(7, f"; out += String::number(int(pick(functions))).view(); out += "("; expr(G_INT, 2); out += ", ";
            expr(G_FLOAT, 2); out += "));\n";
            return;
        }
        }
    }

    void source() {
        out += "namespace fz;\n\nuse scene;\nuse math;\nuse probe;\n\n";
        // 부품 이름을 먼저 정함(함수·부품 몸통이 서로를 가리킴)
        const uint32_t partCount = 1 + pick(3);
        for (uint32_t i = 0; i < partCount; i++) {
            GenPart p;
            p.name = String("P") + String::number(int(i));
            p.other = pick(2) != 0;
            const uint32_t nf = pick(4);
            for (uint32_t f = 0; f < nf; f++) { p.fields.pushBack(GenVar{ String("c") + String::number(int(f)), pick(G_TYPE_COUNT) }); }
            parts.pushBack(static_cast<GenPart&&>(p));
        }
        const uint32_t fnCount = pick(4);
        for (uint32_t i = 0; i < fnCount; i++) {
            // f_i 는 자기와 앞 함수를 부를 수 있음(바닥 없는 재귀도 나옴 — 깊이 상한)
            functions = i + 1;
            vars.clear();
            vars.pushBack(GenVar{ String("a"), G_INT, true });
            vars.pushBack(GenVar{ String("b"), G_FLOAT, true });
            out += "int32_t f"; out += String::number(int(i)).view(); out += "(int32_t a, float b) {\n";
            if (pick(3)) { out += "    if (a > 5 || a < -5) { return a; }\n"; }
            const uint32_t n = 1 + pick(3);
            for (uint32_t k = 0; k < n; k++) { stmt(1, 2); }
            out += "    return "; expr(G_INT, 2); out += ";\n}\n\n";
        }
        functions = fnCount;
        inPart = true;
        for (const GenPart& p : parts) {
            part = &p;
            out += "part "; out += p.name.view(); out += " {\n    int32_t n = 0;\n";
            if (p.other) { out += "    Entity other;\n"; }
            vars.clear();
            for (const GenVar& f : p.fields) {
                out += "    "; out += GEN_TYPE_NAMES[f.type]; out += " "; out += f.name.view();
                static const char* const INITS[] = { " = 3", " = 0.25", " = true", " = { 1, 2, 3 }", " = \"s\"" };
                if (pick(2)) { out += INITS[f.type]; }
                out += ";\n";
                vars.pushBack(GenVar{ f.name.clone(), f.type });
            }
            static const char* const HOOKS[] = { "void update(float dt, Entity self) ", "void onReady(Entity self) ", "void onDestroy(Entity self) " };
            const uint32_t hooks = pick(4) ? 1 : 1 + pick(3);
            for (uint32_t h = 0; h < hooks; h++) {
                out += "\n    "; out += HOOKS[h];
                const size_t mark = vars.size();
                if (h == 0) { vars.pushBack(GenVar{ String("dt"), G_FLOAT, true }); }
                block(1, 3);
                while (vars.size() > mark) { vars.popBack(); }
                out += "\n";
            }
            out += "}\n\n";
        }
        part = nullptr;
    }
};

// ---------------------------------------------------------------- 실어 돌리기

static uint64_t g_loaded = 0, g_rejected = 0, g_placed = 0, g_frames = 0, g_demoted = 0;

/// 단위 하나(원본들)를 새 등록표·런타임에 싣고, 실리면 장에 놓아 돌림. otherParts 는 Entity other 칸을 가진 부품 이름(장이 넣음).
static void loadAndRun(const StringView* paths, const StringView* texts, uint32_t count, const Array<String>* otherParts, bool dump) {
    Scene3D<> scene;
    StageSceneContext ctx(&scene);
    StageRegistry reg;
    CHECK(ctx.registerParts<TestMaterial>(reg));
    ScriptRuntime rt(reg, MODULES, MODULE_COUNT);
    ScriptPermissions perm = ScriptPermissions::modded();
    perm.limits.steps = 200000;
    perm.limits.depth = 48;
    perm.limits.timeNs = 50000000;
    perm.memory = 4 << 20;
    perm.strikes = 2;
    ScriptUnit* u = rt.addUnit("fz", perm);
    for (uint32_t i = 0; i < count; i++) {
        u->addSource(paths[i], texts[i]);
        if (dump) { std::fprintf(stderr, "----- %.*s\n%.*s\n", int(paths[i].size()), paths[i].data(), int(texts[i].size()), texts[i].data()); }
    }
    if (!rt.load(u)) {
        ++g_rejected;
        if (dump) { for (const String& d : u->diagnostics()) { std::fprintf(stderr, "  diag: %s\n", d.cStr()); } }
        CHECK(!u->diagnostics().empty());   // 막으면 까닭이 있음
        return;
    }
    ++g_loaded;
    const ScriptModule& m = u->module();
    String text = "{ \"stage\": 1, \"nodes\": [";
    for (int node = 0; node < 2; node++) {
        text += node ? ", " : " ";
        text += "{ \"key\": \"";
        text += node ? "b" : "a";
        text += "\", \"parts\": [ { \"type\": \"Transform\" }";
        for (uint32_t p = 0; p < m.partCount(); p++) {
            text += ", { \"type\": \"";
            text += m.partInfo(p).name.view();
            text += "\"";
            bool other = false;
            if (otherParts) { for (const String& o : *otherParts) { other = other || o.view() == m.partInfo(p).name.view(); } }
            if (other) { text += node ? ", \"other\": \"@a\"" : ", \"other\": \"@b\""; }
            text += " }";
        }
        text += " ] }";
    }
    text += " ] }";
    StageRecord r;
    uint32_t line = 0;
    if (StageRecord::parse(text.cStr(), text.size(), &r, &line) != StageRecord::Result::OK) {
        if (dump) { std::fprintf(stderr, "  stage text did not parse (line %u): %s\n", line, text.cStr()); }
        return;
    }
    {
        Stage s;
        if (s.place(r, reg)) {
            ++g_placed;
            for (int f = 0; f < 4; f++) {
                Updator::update(Duration::ms(16));
                ++g_frames;
            }
        }
    }
    g_demoted += u->demoted() ? 1 : 0;
    for (int i = 0; i < 3; ++i) { Updator::update(Duration::ms(1)); }   // 지운 부품·엔티티를 걷음
    CHECK(u->budget().used == 0);
    if (u->budget().used != 0) { std::fprintf(stderr, "    budget left %lld\n", (long long)u->budget().used); }
}

// ---------------------------------------------------------------- 바이트 대상

static uint64_t fnv(const uint8_t* p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

/// 바이트를 한 번 망가뜨림.
static void mutateBytes(Rng& rng, Array<uint8_t>* b) {
    const uint32_t n = uint32_t(b->size());
    switch (rng.below(6)) {
    case 0:
        if (n) { (*b)[rng.below(n)] ^= uint8_t(1u << rng.below(8)); }
        return;
    case 1:
        if (n) { (*b)[rng.below(n)] = uint8_t(rng.below(256)); }
        return;
    case 2: {   // 낱말(u32) 자리에 경계 값
        if (n < 4) { return; }
        static const uint32_t VALS[] = { 0, 1, 2, 0x7fffffffu, 0x80000000u, 0xffffffffu, 0xfffffffeu, 0x10000u, 64, 255 };
        const uint32_t at = rng.below(n - 3) & ~3u;
        const uint32_t v = VALS[rng.below(10)];
        std::memcpy(b->data() + at, &v, 4);
        return;
    }
    case 3: {   // 자르기
        const uint32_t keep = n ? rng.below(n) : 0;
        while (b->size() > keep) { b->popBack(); }
        return;
    }
    case 4: {   // 바이트 끼우기
        const uint32_t at = rng.below(n + 1);
        Array<uint8_t> o;
        for (uint32_t i = 0; i < at; i++) { o.pushBack((*b)[i]); }
        const uint32_t k = 1 + rng.below(8);
        for (uint32_t i = 0; i < k; i++) { o.pushBack(uint8_t(rng.below(256))); }
        for (uint32_t i = at; i < n; i++) { o.pushBack((*b)[i]); }
        *b = static_cast<Array<uint8_t>&&>(o);
        return;
    }
    default: {   // 구간 지우기
        if (!n) { return; }
        const uint32_t at = rng.below(n);
        const uint32_t len = 1 + rng.below(n - at < 32 ? n - at : 32);
        Array<uint8_t> o;
        for (uint32_t i = 0; i < n; i++) { if (i < at || i >= at + len) { o.pushBack((*b)[i]); } }
        *b = static_cast<Array<uint8_t>&&>(o);
        return;
    }
    }
}

static bool sameBytes(const Array<uint8_t>& a, const Array<uint8_t>& b) {
    return a.size() == b.size() && (a.empty() || std::memcmp(a.data(), b.data(), a.size()) == 0);
}

// ---------------------------------------------------------------- main

int main(int argc, char** argv) {
    setLogSink(sink, nullptr);
    if (argc < 2) {
        std::fprintf(stderr, "usage: test_script_fuzz <corpus folder>\n");
        return 2;
    }
    const String folder = String(argv[1]) + "/";
    for (uint32_t i = 0; i < CORPUS_COUNT; i++) {
        const bool ok = readFile(folder + CORPUS_NAMES[i], &g_corpus[i]);
        CHECK(ok);
        if (!ok) { std::fprintf(stderr, "  cannot read %s%s\n", folder.cStr(), CORPUS_NAMES[i]); return 1; }
    }
    const char* secEnv = std::getenv("YR_FUZZ_SECONDS");
    const char* seedEnv = std::getenv("YR_FUZZ_SEED");
    const char* oneEnv = std::getenv("YR_FUZZ_ONE");
    const bool trace = std::getenv("YR_FUZZ_TRACE") != nullptr;
    const bool dump = std::getenv("YR_FUZZ_DUMP") != nullptr;
    const double seconds = secEnv ? std::atof(secEnv) : 60.0;
    const uint64_t seed = seedEnv ? std::strtoull(seedEnv, nullptr, 10) : 1;
    const bool one = oneEnv != nullptr;
    const uint64_t oneIter = one ? std::strtoull(oneEnv, nullptr, 10) : 0;
    std::fprintf(stderr, "scriptfuzz: seed %llu, %.0f s\n", (unsigned long long)seed, seconds);

    StringView paths[CORPUS_COUNT];
    StringView texts[CORPUS_COUNT];
    for (uint32_t i = 0; i < CORPUS_COUNT; i++) { paths[i] = StringView(CORPUS_NAMES[i]); texts[i] = g_corpus[i].view(); }

    // 말뭉치가 그대로 실리고 돌아야 함(바탕 대조)
    const uint64_t before = g_loaded;
    loadAndRun(paths, texts, CORPUS_COUNT, nullptr, false);
    CHECK(g_loaded == before + 1);

    // ③ 묶음 바탕: 서명 없음·시험 키(씨앗 고정 — 시험 전용, 비밀 아님)로 서명
    ScriptBundle bundle;
    for (uint32_t i = 0; i < CORPUS_COUNT; i++) { bundle.add(paths[i], texts[i]); }
    Array<uint8_t> plainBundle, signedBundle;
    bundle.write(&plainBundle);
    uint8_t seedBytes[ScriptBundle::SEED_SIZE];
    for (uint32_t i = 0; i < ScriptBundle::SEED_SIZE; i++) { seedBytes[i] = uint8_t(i * 37 + 11); }
    const ScriptKey key = ScriptBundle::publicKey(seedBytes);
    bundle.sign(seedBytes);
    bundle.write(&signedBundle);
    {
        ScriptBundle b;
        CHECK(b.read(signedBundle.data(), signedBundle.size()) && b.verify(key));
    }

    // ④ 캐시 바탕: 말뭉치를 컴파일해 saveCache
    Array<uint8_t> cache;
    {
        Scene3D<> scene;
        StageSceneContext ctx(&scene);
        StageRegistry reg;
        CHECK(ctx.registerParts<TestMaterial>(reg));
        ScriptRuntime rt(reg, MODULES, MODULE_COUNT);
        ScriptUnit* u = rt.addUnit("fz", ScriptPermissions::modded());
        for (uint32_t i = 0; i < CORPUS_COUNT; i++) { u->addSource(paths[i], texts[i]); }
        CHECK(rt.load(u) && u->module().save(&cache));   // 모듈 바이트(단위 캐시 = 머리 16 바이트 + 이것)
    }
    CHECK(cache.size() > 24 && fnv(cache.data() + 24, cache.size() - 24) == [&] { uint64_t s = 0; std::memcpy(&s, cache.data() + 16, 8); return s; }());
    // 캐시를 읽을 런타임(엔진 이름을 다시 묶는 api)
    Scene3D<> cacheScene;
    StageSceneContext cacheCtx(&cacheScene);
    StageRegistry cacheReg;
    CHECK(cacheCtx.registerParts<TestMaterial>(cacheReg));
    ScriptRuntime cacheRt(cacheReg, MODULES, MODULE_COUNT);
    {
        ScriptModule m;
        CHECK(m.load(cache.data(), cache.size(), &cacheRt.api()));
    }

    uint64_t genLoaded = 0, genPlaced = 0;
    uint64_t counts[4] = {}, bundleRead = 0, bundleForged = 0, cacheRaw = 0, cacheFixed = 0, cacheFixedOk = 0;
    const TimePoint start = TimePoint::now();
    for (g_iter = one ? oneIter : 0;; ++g_iter) {
        if (one ? g_iter != oneIter : (TimePoint::now() - start).seconds() >= seconds) { break; }
        if (trace) { std::fprintf(stderr, "iter %llu\n", (unsigned long long)g_iter); std::fflush(stderr); }
        Rng rng = Rng(seed).split(g_iter);
        const uint32_t target = rng.below(100) < 40 ? 0 : (rng.below(100) < 60 ? 1 : 2 + rng.below(2));
        ++counts[target];
        if (target == 0) {   // ① 원본 변이
            const uint32_t file = rng.below(CORPUS_COUNT);
            String text = g_corpus[file].clone();
            const uint32_t rounds = 1 + rng.below(4);
            for (uint32_t k = 0; k < rounds; k++) { mutateText(rng, &text); }
            StringView ts[CORPUS_COUNT];
            for (uint32_t i = 0; i < CORPUS_COUNT; i++) { ts[i] = i == file ? text.view() : texts[i]; }
            loadAndRun(paths, ts, CORPUS_COUNT, nullptr, dump);
        } else if (target == 1) {   // ② 문법 생성
            Gen g;
            g.rng = &rng;
            g.source();
            Array<String> others;
            for (const GenPart& p : g.parts) { if (p.other) { others.pushBack(String("fz::") + p.name.view()); others.pushBack(p.name.clone()); } }
            const StringView path("gen.yrs");
            const StringView text = g.out.view();
            const uint64_t l0 = g_loaded, p0 = g_placed;
            loadAndRun(&path, &text, 1, &others, dump);
            genLoaded += g_loaded - l0;
            genPlaced += g_placed - p0;
        } else if (target == 2) {   // ③ 묶음 바이트
            const bool sig = rng.below(2) != 0;
            Array<uint8_t> b = (sig ? signedBundle : plainBundle).clone();
            const uint32_t rounds = 1 + rng.below(3);
            for (uint32_t k = 0; k < rounds; k++) { mutateBytes(rng, &b); }
            ScriptBundle r;
            if (r.read(b.data(), b.size())) {
                ++bundleRead;
                const bool changed = !sameBytes(b, signedBundle);
                if (changed && r.verify(key)) { ++bundleForged; }
                CHECK(!(changed && r.verify(key)));   // 위조 없음
                if (!r.isSigned() && r.fileCount() > 0 && r.fileCount() <= 16) {
                    StringView ps[16], tx[16];
                    for (uint32_t i = 0; i < r.fileCount(); i++) { ps[i] = r.path(i); tx[i] = r.text(i); }
                    loadAndRun(ps, tx, r.fileCount(), nullptr, dump);
                }
            }
        } else {   // ④ 캐시 바이트
            Array<uint8_t> b = cache.clone();
            const uint32_t rounds = 1 + rng.below(3);
            for (uint32_t k = 0; k < rounds; k++) { mutateBytes(rng, &b); }
            const bool fix = rng.below(2) != 0 && b.size() >= 24;
            if (fix) {
                const uint64_t s = fnv(b.data() + 24, b.size() - 24);
                std::memcpy(b.data() + 16, &s, 8);
            }
            ScriptModule m;
            const bool ok = m.load(b.data(), b.size(), &cacheRt.api());
            if (fix) {
                ++cacheFixed;
                cacheFixedOk += ok ? 1 : 0;
            } else {
                ++cacheRaw;
                CHECK(!ok || sameBytes(b, cache));   // 체크섬이 그대로면 바뀐 바이트는 막힘
            }
        }
    }
    const double took = (TimePoint::now() - start).seconds();
    std::fprintf(stderr, "  %llu iterations in %.1f s: source mutation %llu, generated %llu, bundle bytes %llu, cache bytes %llu\n",
        (unsigned long long)g_iter, took, (unsigned long long)counts[0], (unsigned long long)counts[1], (unsigned long long)counts[2], (unsigned long long)counts[3]);
    std::fprintf(stderr, "  units loaded %llu (placed %llu, %llu frames, demoted %llu), rejected %llu\n",
        (unsigned long long)g_loaded, (unsigned long long)g_placed, (unsigned long long)g_frames, (unsigned long long)g_demoted, (unsigned long long)g_rejected);
    std::fprintf(stderr, "  generated: loaded %llu, placed %llu\n", (unsigned long long)genLoaded, (unsigned long long)genPlaced);
    std::fprintf(stderr, "  bundles read %llu (forged %llu), cache raw %llu (all rejected unless unchanged), cache re-summed %llu (loaded %llu)\n",
        (unsigned long long)bundleRead, (unsigned long long)bundleForged, (unsigned long long)cacheRaw, (unsigned long long)cacheFixed, (unsigned long long)cacheFixedOk);
    // 생성기가 실제로 VM 깊이 닿는지(생성 원본 대부분이 실려 돌아야 함 — 생성기가 망가지면 이 시험은 빈 돌림)
    CHECK(one || counts[1] == 0 || genPlaced * 4 >= counts[1]);
    std::fprintf(stderr, "%s: %d checks, %d failed\n", g_failed ? "FAILED" : "OK", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
