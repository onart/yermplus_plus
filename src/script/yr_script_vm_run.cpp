#include "yr_script_vm.h"

#include <cstdio>
#include <cstring>
#include <new>
#include "../core/yr_generic_update.h"
#include "../core/yr_log.h"
#include "../core/yr_scripting.h"
#include "../core/yr_time.h"
#include "../math/yr_math.h"
#include "yr_script_api.h"

// 해석 실행(ScriptVm)·값 다루기(ScriptValues). 모듈 짓기·검사·최적화(yr_script_vm.cpp)와 번역 단위를 나눠, 최적화기 코드가 바뀌어도
// 실행 루프의 코드 배치가 흔들리지 않게 함(spec-57 JO4 — JO2c 에서 같은 run() 이 MSVC 에서 15% 느려진 일).

// 디스패치(spec-57 JO4): clang·gcc 는 computed goto, MSVC 는 switch(범위 검사 없음). 명령 계수 판은 switch(셈을 한 자리에서).
// wasm 은 간접 점프가 없어 goto 가 한 자리 switch 로 다시 풀리고 더 느림(JO5 web 측정 — Arith +11%) → switch.
#if !defined(YR_SCRIPT_THREADED)
#if (defined(__GNUC__) || defined(__clang__)) && !defined(__wasm__) && !YR_SCRIPT_OPSTATS
#define YR_SCRIPT_THREADED 1
#else
#define YR_SCRIPT_THREADED 0
#endif
#endif
#if defined(_MSC_VER) && !defined(__clang__)
#define YR_UNREACHABLE() __assume(0)
#else
#define YR_UNREACHABLE() __builtin_unreachable()
#endif

namespace yr {

    namespace {

        using Op = ScriptOpcode;
        constexpr uint16_t VOID_TYPE = 0xFFFF;

        uint32_t slotsOf(uint32_t size) { return (size + 7) / 8; }

        // ---- 칸 읽기·쓰기(작은 끝 — x64·arm64·wasm 모두). 32비트 이하는 아래, 쓸 때 위는 0.

        inline uint32_t rdU32(const uint64_t* fp, uint16_t s) { return uint32_t(fp[s]); }
        inline int32_t rdI32(const uint64_t* fp, uint16_t s) { return int32_t(uint32_t(fp[s])); }
        inline uint64_t rdU64(const uint64_t* fp, uint16_t s) { return fp[s]; }
        inline int64_t rdI64(const uint64_t* fp, uint16_t s) { return int64_t(fp[s]); }
        inline float rdF32(const uint64_t* fp, uint16_t s) {
            const uint32_t bits = uint32_t(fp[s]);
            float f;
            std::memcpy(&f, &bits, 4);
            return f;
        }
        inline bool rdBool(const uint64_t* fp, uint16_t s) { return uint8_t(fp[s]) != 0; }
        inline void* rdPtr(const uint64_t* fp, uint16_t s) {
            void* p;
            std::memcpy(&p, fp + s, sizeof(p));
            return p;
        }
        inline void wrU32(uint64_t* fp, uint16_t s, uint32_t v) { fp[s] = v; }
        inline void wrU64(uint64_t* fp, uint16_t s, uint64_t v) { fp[s] = v; }
        inline void wrF32(uint64_t* fp, uint16_t s, float f) {
            uint32_t bits;
            std::memcpy(&bits, &f, 4);
            fp[s] = bits;
        }
        inline void wrBool(uint64_t* fp, uint16_t s, bool b) { fp[s] = b ? 1u : 0u; }
        inline void wrPtr(uint64_t* fp, uint16_t s, const void* p) {
            fp[s] = 0;
            std::memcpy(fp + s, &p, sizeof(p));
        }
        /// n 성분 float 벡터(칸 s 부터).
        inline void rdVec(const uint64_t* fp, uint16_t s, float* v, uint32_t n) { std::memcpy(v, fp + s, n * 4); }
        /// 남는 칸 바이트(vec3 의 넷째)는 0.
        inline void wrVec(uint64_t* fp, uint16_t s, const float* v, uint32_t n) {
            if (n == 3) { fp[s + 1] = 0; }
            std::memcpy(fp + s, v, n * 4);
        }

        const char* statusText(ScriptStatus s) {
            switch (s) {
                case ScriptStatus::OK: return "ok";
                case ScriptStatus::STEP_LIMIT: return "step limit";
                case ScriptStatus::DEPTH_LIMIT: return "depth limit";
                case ScriptStatus::STACK_LIMIT: return "stack limit";
                case ScriptStatus::MEMORY_LIMIT: return "memory limit";
                case ScriptStatus::TIME_LIMIT: return "time limit";
                case ScriptStatus::BAD_CALL: return "bad call";
                case ScriptStatus::NULL_ACCESS: return "null access (removed part or null pointer)";
            }
            return "?";
        }


    }

    /// 타입 ops 를 struct 칸까지 펼쳐 부르는 꼴. 싼 타입은 memcpy·0 채움.
    class ScriptValues {
    public:
        explicit ScriptValues(const ScriptModule& m) : types_(m.types_.data()) {}

        void construct(uint16_t type, void* at) const {
            const ScriptModule::Type& t = types_[type];
            if (t.ops) {
                t.ops->construct(t.user, at);
                return;
            }
            std::memset(at, 0, t.size);
            for (const ScriptField& f : t.fields) { construct(f.type, static_cast<char*>(at) + f.offset); }
        }
        void copyConstruct(uint16_t type, void* at, const void* from) const {
            const ScriptModule::Type& t = types_[type];
            if (t.ops) {
                t.ops->copyConstruct(t.user, at, from);
                return;
            }
            std::memmove(at, from, t.size);
            for (const ScriptField& f : t.fields) {
                copyConstruct(f.type, static_cast<char*>(at) + f.offset, static_cast<const char*>(from) + f.offset);
            }
        }
        void moveConstruct(uint16_t type, void* at, void* from) const {
            const ScriptModule::Type& t = types_[type];
            if (t.ops) {
                t.ops->moveConstruct(t.user, at, from);
                return;
            }
            std::memmove(at, from, t.size);
            for (const ScriptField& f : t.fields) {
                moveConstruct(f.type, static_cast<char*>(at) + f.offset, static_cast<char*>(from) + f.offset);
            }
        }
        /// 대입: 싼 바이트는 비싼 칸 사이 틈만 복사(산 비싼 값을 덮지 않게), 비싼 칸은 칸마다 대입.
        void copyAssign(uint16_t type, void* at, const void* from) const {
            const ScriptModule::Type& t = types_[type];
            if (t.ops) {
                t.ops->copyAssign(t.user, at, from);
                return;
            }
            if (at == from) { return; }
            uint32_t cursor = 0;
            for (const ScriptField& f : t.fields) {
                std::memmove(static_cast<char*>(at) + cursor, static_cast<const char*>(from) + cursor, f.offset - cursor);
                copyAssign(f.type, static_cast<char*>(at) + f.offset, static_cast<const char*>(from) + f.offset);
                cursor = f.offset + types_[f.type].size;
            }
            std::memmove(static_cast<char*>(at) + cursor, static_cast<const char*>(from) + cursor, t.size - cursor);
        }
        void moveAssign(uint16_t type, void* at, void* from) const {
            const ScriptModule::Type& t = types_[type];
            if (t.ops) {
                t.ops->moveAssign(t.user, at, from);
                return;
            }
            if (at == from) { return; }
            uint32_t cursor = 0;
            for (const ScriptField& f : t.fields) {
                std::memmove(static_cast<char*>(at) + cursor, static_cast<char*>(from) + cursor, f.offset - cursor);
                moveAssign(f.type, static_cast<char*>(at) + f.offset, static_cast<char*>(from) + f.offset);
                cursor = f.offset + types_[f.type].size;
            }
            std::memmove(static_cast<char*>(at) + cursor, static_cast<char*>(from) + cursor, t.size - cursor);
        }
        /// C++ 처럼 칸 역순.
        void destroy(uint16_t type, void* at) const {
            const ScriptModule::Type& t = types_[type];
            if (t.ops) {
                t.ops->destroy(t.user, at);
                return;
            }
            for (uint32_t i = uint32_t(t.fields.size()); i-- > 0;) {
                destroy(t.fields[i].type, static_cast<char*>(at) + t.fields[i].offset);
            }
        }
        int64_t heap(uint16_t type, const void* at) const {
            const ScriptModule::Type& t = types_[type];
            if (t.ops) { return t.ops->heapBytes ? int64_t(t.ops->heapBytes(t.user, at)) : 0; }
            int64_t sum = 0;
            for (const ScriptField& f : t.fields) { sum += heap(f.type, static_cast<const char*>(at) + f.offset); }
            return sum;
        }
        bool costly(uint16_t type) const { return types_[type].costly; }

    private:
        const ScriptModule::Type* types_;
    };

    void ScriptModule::constructValue(uint16_t type, void* at) const { ScriptValues(*this).construct(type, at); }
    void ScriptModule::moveConstructValue(uint16_t type, void* at, void* from) const { ScriptValues(*this).moveConstruct(type, at, from); }
    void ScriptModule::destroyValue(uint16_t type, void* at) const { ScriptValues(*this).destroy(type, at); }
    int64_t ScriptModule::heapBytes(uint16_t type, const void* at) const { return ScriptValues(*this).heap(type, at); }

    // ======================================================================== 명령 계수(JO0)

#if YR_SCRIPT_OPSTATS
    namespace {
        ScriptOpStats g_opStats = {};
        const char* const OP_NAMES[] = {
            "NOP", "BREAK", "MOV", "MOVN", "LOADI", "LOADK", "LOADKN", "ADD_I32", "SUB_I32", "MUL_I32", "DIV_I32", "MOD_I32", "DIV_U32",
            "MOD_U32", "AND_I32", "OR_I32", "XOR_I32", "SHL_I32", "SHR_I32", "SHR_U32", "NEG_I32", "NOT_I32", "EQ_I32", "NE_I32", "LT_I32",
            "LE_I32", "LT_U32", "LE_U32", "ADD_I64", "SUB_I64", "MUL_I64", "DIV_I64", "MOD_I64", "DIV_U64", "MOD_U64", "AND_I64", "OR_I64",
            "XOR_I64", "SHL_I64", "SHR_I64", "SHR_U64", "NEG_I64", "NOT_I64", "EQ_I64", "NE_I64", "LT_I64", "LE_I64", "LT_U64", "LE_U64",
            "ADD_F32", "SUB_F32", "MUL_F32", "DIV_F32", "NEG_F32", "EQ_F32", "NE_F32", "LT_F32", "LE_F32", "ADD_V2", "SUB_V2", "MUL_V2",
            "DIV_V2", "NEG_V2", "SCALE_V2", "DIVS_V2", "ADD_V3", "SUB_V3", "MUL_V3", "DIV_V3", "NEG_V3", "SCALE_V3", "DIVS_V3", "ADD_V4",
            "SUB_V4", "MUL_V4", "DIV_V4", "NEG_V4", "SCALE_V4", "DIVS_V4", "QMUL", "QROT", "NOT_B", "I32_F32", "U32_F32", "I64_F32",
            "U64_F32", "F32_I32", "F32_U32", "F32_I64", "F32_U64", "I32_I64", "U32_U64", "I64_I32", "SEXT8", "ZEXT8", "SEXT16", "ZEXT16",
            "ADDR", "PADD", "LD_I8", "LD_U8", "LD_I16", "LD_U16", "LD_32", "LD_64", "ST_8", "ST_16", "ST_32", "ST_64", "LDB", "STB",
            "VCONSTRUCT", "VCOPY", "VMOVE", "VCOPY_ASSIGN", "VMOVE_ASSIGN", "VDESTROY", "STR_K", "STR_CAT", "STR_EQ", "STR_LEN", "JMP",
            "JT", "JF", "CALL", "RET", "NCALL", "NFIELD", "PCHECK", "PGET", "PHAS", "PATTACH", "PREMOVE",
            "JLT_I32", "JLE_I32", "JEQ_I32", "JNE_I32", "JLTI_I32", "JLEI_I32", "JGTI_I32", "JGEI_I32", "JEQI_I32", "JNEI_I32", "ADDI_I32",
        };
        static_assert(sizeof(OP_NAMES) / sizeof(OP_NAMES[0]) == size_t(Op::COUNT_), "OP_NAMES must follow ScriptOpcode");
    }
    ScriptOpStats& scriptOpStats() { return g_opStats; }
    const char* scriptOpcodeName(ScriptOpcode op) { return size_t(op) < size_t(Op::COUNT_) ? OP_NAMES[size_t(op)] : "?"; }
#endif

    // ======================================================================== ScriptVm

    ScriptVm::ScriptVm(uint32_t stackBytes) {
        stackSlots_ = (slotsOf(stackBytes) + 1) & ~1u;
        if (stackSlots_ == 0) { stackSlots_ = 2; }
        stack_ = static_cast<uint64_t*>(::operator new(size_t(stackSlots_) * 8, std::align_val_t(16)));
        std::memset(stack_, 0, size_t(stackSlots_) * 8);
    }

    ScriptVm::~ScriptVm() { ::operator delete(stack_, std::align_val_t(16)); }

    void ScriptVm::setBreakHook(ScriptBreakHook hook, void* user) {
        hook_ = hook;
        hookUser_ = user;
    }

    ScriptStatus ScriptVm::call(const ScriptModule& module, uint32_t func, const void* args, uint32_t argBytes, void* result,
                                const ScriptLimits& limits, ScriptBudget* budget) {
        if (running_ || !module.valid_ || func >= module.functions_.size()) { return ScriptStatus::BAD_CALL; }
        const ScriptModule::Function& f = module.functions_[func];
        if (argBytes > uint32_t(f.paramSlots) * 8 || (f.retType != VOID_TYPE && !result)) { return ScriptStatus::BAD_CALL; }
        steps_ = 0;
#if YR_SCRIPT_OPSTATS
        g_opStats.calls++;
#endif
        if (f.frameSlots > stackSlots_) {
            report_ = String("script: stack limit\n  at ") + f.name.view() + "\n";
            detail::logLine(report_.cStr(), LogLevel::FAILURE);
            return ScriptStatus::STACK_LIMIT;
        }
        // 훅 부름은 칸이 적어 CRT memset·memcpy 부름보다 칸 루프가 빠름(spec-57 JO1).
        for (uint32_t i = 0, n = f.frameSlots; i < n; i++) { stack_[i] = 0; }
        if (argBytes) { std::memcpy(stack_, args, argBytes); }
        Frame top;
        top.func = func;
        top.pc = 0;
        top.base = 0;
        frames_.clear();
        frames_.pushBack(top);
        running_ = true;
        const ScriptStatus s = run(module, limits, budget);
        running_ = false;
        if (s != ScriptStatus::OK || f.retType == VOID_TYPE) { return s; }
        ScriptValues values(module);
        if (values.costly(f.retType)) {
            // 옮겨 나가는 값의 힙은 셈에 그대로 남음(단위 메모리) — 옮긴 차만 더함, 옮겨진 칸은 셈째 부숨.
            const int64_t before = budget ? values.heap(f.retType, stack_) : 0;
            values.moveConstruct(f.retType, result, stack_);
            if (budget) { budget->used += values.heap(f.retType, result) - before; }
            values.destroy(f.retType, stack_);
        }
        else { std::memcpy(result, stack_, module.types_[f.retType].size); }
        return s;
    }

    ScriptStatus ScriptVm::callEach(const ScriptModule& module, uint32_t func, ScriptNext next, void* user, const ScriptLimits& limits,
                                    ScriptBudget* budget) {
        if (running_ || !module.valid_ || func >= module.functions_.size() || !next) { return ScriptStatus::BAD_CALL; }
        const ScriptModule::Function& f = module.functions_[func];
        if (f.retType != VOID_TYPE) { return ScriptStatus::BAD_CALL; }
        // 첫 부름은 여기서, 그다음은 run 의 바깥 RET 이 이어 감(같은 시작)
        uint64_t args[8];
        uint32_t argBytes = 0;
        if (!next(user, args, &argBytes)) { return ScriptStatus::OK; }
        if (argBytes > uint32_t(f.paramSlots) * 8 || argBytes > sizeof(args)) { return ScriptStatus::BAD_CALL; }
        steps_ = 0;
#if YR_SCRIPT_OPSTATS
        g_opStats.calls++;
#endif
        if (f.frameSlots > stackSlots_) {
            report_ = String("script: stack limit\n  at ") + f.name.view() + "\n";
            detail::logLine(report_.cStr(), LogLevel::FAILURE);
            return ScriptStatus::STACK_LIMIT;
        }
        for (uint32_t i = 0, n = f.frameSlots; i < n; i++) { stack_[i] = 0; }
        if (argBytes) { std::memcpy(stack_, args, argBytes); }
        Frame top;
        top.func = func;
        frames_.clear();
        frames_.pushBack(top);
        eachNext_ = next;
        eachUser_ = user;
        running_ = true;
        const ScriptStatus s = run(module, limits, budget);
        running_ = false;
        eachNext_ = nullptr;
        return s;
    }

    ScriptStatus ScriptVm::run(const ScriptModule& m, const ScriptLimits& limits, ScriptBudget* budget) {
        const ScriptValues values(m);
        TimePoint start = limits.timeNs > 0 ? TimePoint::now() : TimePoint();
        Frame* fr = &frames_.back();
        const uint32_t topFunc = fr->func;
        const ScriptModule::Function* fn = &m.functions_[fr->func];
        const ScriptOp* code = fn->code.data();
        uint64_t* fp = stack_ + fr->base;
        uint32_t pc = 0;
        ScriptStatus why = ScriptStatus::OK;
        // 중단 때 파괴 표를 볼 pc(다음에 실행할 명령)와 보고할 pc.
        uint32_t livePc = 0, reportPc = 0;

// 값 명령의 힙 바이트 셈(앞 → 뒤 차를 더함). 넘으면 이 명령은 끝난 채 중단.
#define YR_CHARGE_BEGIN(TYPE, P, Q) \
        const bool charging = budget && values.costly(TYPE); \
        const int64_t heapBefore = charging ? ((P) ? values.heap(TYPE, P) : 0) + ((Q) ? values.heap(TYPE, Q) : 0) : 0
#define YR_CHARGE_END(TYPE, P, Q) \
        if (charging) { \
            budget->used += ((P) ? values.heap(TYPE, P) : 0) + ((Q) ? values.heap(TYPE, Q) : 0) - heapBefore; \
            if (budget->limit > 0 && budget->used > budget->limit) { \
                why = ScriptStatus::MEMORY_LIMIT; \
                livePc = pc + 1; \
                reportPc = pc; \
                goto abort; \
            } \
        }
// 뒤로 가는 점프·부름에서 단계 셈.
#define YR_COUNT_STEP() \
        do { \
            steps_++; \
            if (limits.steps > 0 && steps_ > limits.steps) { why = ScriptStatus::STEP_LIMIT; } \
            else if (limits.timeNs > 0 && (steps_ & 255) == 0 && (TimePoint::now() - start).nanoseconds() > limits.timeNs) { \
                why = ScriptStatus::TIME_LIMIT; \
            } \
            if (why != ScriptStatus::OK) { \
                livePc = pc; \
                reportPc = pc; \
                goto abort; \
            } \
        } while (false)
#define YR_BIN(T_RD, T_WR, EXPR) \
        { \
            const auto x = T_RD(fp, ins.b); \
            const auto y = T_RD(fp, ins.c); \
            T_WR(fp, ins.a, EXPR); \
            YR_NEXT; \
        }
#define YR_VEC(N, EXPR) \
        { \
            float x[4], y[4], r[4]; \
            rdVec(fp, ins.b, x, N); \
            rdVec(fp, ins.c, y, N); \
            for (uint32_t i = 0; i < N; i++) { r[i] = EXPR; } \
            wrVec(fp, ins.a, r, N); \
            YR_NEXT; \
        }
#define YR_VNEG(N) \
        { \
            float x[4]; \
            rdVec(fp, ins.b, x, N); \
            for (uint32_t i = 0; i < N; i++) { x[i] = -x[i]; } \
            wrVec(fp, ins.a, x, N); \
            YR_NEXT; \
        }
#define YR_VDIVS(N) \
        { \
            float x[4]; \
            rdVec(fp, ins.b, x, N); \
            const float k = rdF32(fp, ins.c); \
            for (uint32_t i = 0; i < N; i++) { x[i] = x[i] / k; } \
            wrVec(fp, ins.a, x, N); \
            YR_NEXT; \
        }
#define YR_VSCALE(N) \
        { \
            float x[4]; \
            rdVec(fp, ins.b, x, N); \
            const float k = rdF32(fp, ins.c); \
            for (uint32_t i = 0; i < N; i++) { x[i] = x[i] * k; } \
            wrVec(fp, ins.a, x, N); \
            YR_NEXT; \
        }

#if YR_SCRIPT_THREADED
        // 명령 끝마다 다음 명령으로 바로 뜀(computed goto) — 뛰는 자리가 명령마다 따로라 예측기가 명령 쌍을 따로 배움(spec-57 JO4).
        static const void* const OP_TABLE[] = {
            &&op_NOP, &&op_BREAK, &&op_MOV, &&op_MOVN, &&op_LOADI, &&op_LOADK, &&op_LOADKN, &&op_ADD_I32,
            &&op_SUB_I32, &&op_MUL_I32, &&op_DIV_I32, &&op_MOD_I32, &&op_DIV_U32, &&op_MOD_U32, &&op_AND_I32, &&op_OR_I32,
            &&op_XOR_I32, &&op_SHL_I32, &&op_SHR_I32, &&op_SHR_U32, &&op_NEG_I32, &&op_NOT_I32, &&op_EQ_I32, &&op_NE_I32,
            &&op_LT_I32, &&op_LE_I32, &&op_LT_U32, &&op_LE_U32, &&op_ADD_I64, &&op_SUB_I64, &&op_MUL_I64, &&op_DIV_I64,
            &&op_MOD_I64, &&op_DIV_U64, &&op_MOD_U64, &&op_AND_I64, &&op_OR_I64, &&op_XOR_I64, &&op_SHL_I64, &&op_SHR_I64,
            &&op_SHR_U64, &&op_NEG_I64, &&op_NOT_I64, &&op_EQ_I64, &&op_NE_I64, &&op_LT_I64, &&op_LE_I64, &&op_LT_U64,
            &&op_LE_U64, &&op_ADD_F32, &&op_SUB_F32, &&op_MUL_F32, &&op_DIV_F32, &&op_NEG_F32, &&op_EQ_F32, &&op_NE_F32,
            &&op_LT_F32, &&op_LE_F32, &&op_ADD_V2, &&op_SUB_V2, &&op_MUL_V2, &&op_DIV_V2, &&op_NEG_V2, &&op_SCALE_V2,
            &&op_DIVS_V2, &&op_ADD_V3, &&op_SUB_V3, &&op_MUL_V3, &&op_DIV_V3, &&op_NEG_V3, &&op_SCALE_V3, &&op_DIVS_V3,
            &&op_ADD_V4, &&op_SUB_V4, &&op_MUL_V4, &&op_DIV_V4, &&op_NEG_V4, &&op_SCALE_V4, &&op_DIVS_V4, &&op_QMUL,
            &&op_QROT, &&op_NOT_B, &&op_I32_F32, &&op_U32_F32, &&op_I64_F32, &&op_U64_F32, &&op_F32_I32, &&op_F32_U32,
            &&op_F32_I64, &&op_F32_U64, &&op_I32_I64, &&op_U32_U64, &&op_I64_I32, &&op_SEXT8, &&op_ZEXT8, &&op_SEXT16,
            &&op_ZEXT16, &&op_ADDR, &&op_PADD, &&op_LD_I8, &&op_LD_U8, &&op_LD_I16, &&op_LD_U16, &&op_LD_32,
            &&op_LD_64, &&op_ST_8, &&op_ST_16, &&op_ST_32, &&op_ST_64, &&op_LDB, &&op_STB, &&op_VCONSTRUCT,
            &&op_VCOPY, &&op_VMOVE, &&op_VCOPY_ASSIGN, &&op_VMOVE_ASSIGN, &&op_VDESTROY, &&op_STR_K, &&op_STR_CAT, &&op_STR_EQ,
            &&op_STR_LEN, &&op_JMP, &&op_JT, &&op_JF, &&op_CALL, &&op_RET, &&op_NCALL, &&op_NFIELD,
            &&op_PCHECK, &&op_PGET, &&op_PHAS, &&op_PATTACH, &&op_PREMOVE, &&op_JLT_I32, &&op_JLE_I32, &&op_JEQ_I32,
            &&op_JNE_I32, &&op_JLTI_I32, &&op_JLEI_I32, &&op_JGTI_I32, &&op_JGEI_I32, &&op_JEQI_I32, &&op_JNEI_I32, &&op_ADDI_I32,
        };
        static_assert(sizeof(OP_TABLE) / sizeof(OP_TABLE[0]) == size_t(Op::COUNT_), "OP_TABLE must follow ScriptOpcode");
#define YR_OP(X) op_##X
#define YR_NEXT \
        do { \
            pc++; \
            ins = code[pc]; \
            goto* OP_TABLE[ins.op]; \
        } while (false)
#define YR_DISPATCH \
        do { \
            ins = code[pc]; \
            goto* OP_TABLE[ins.op]; \
        } while (false)
    enter:
        {
#else
#define YR_OP(X) case Op::X
#define YR_NEXT break
#define YR_DISPATCH continue
    enter:
        for (;;) {
#endif
            ScriptOp ins = code[pc];
        redispatch:
#if YR_SCRIPT_OPSTATS
            if (ins.op < uint16_t(Op::COUNT_)) { g_opStats.ops[ins.op]++; }
            if (!g_opStats.pcFull) {
                const uintptr_t key = uintptr_t(code + pc);
                uint32_t h = uint32_t((key >> 3) * 2654435761u) & 4095u;
                for (uint32_t probe = 0;; probe++, h = (h + 1) & 4095u) {
                    ScriptPcStat& st = g_opStats.pcs[h];
                    if (st.code == code && st.pc == pc) {
                        st.hits++;
                        break;
                    }
                    if (!st.code) {
                        st.code = code;
                        st.func = fr->func;
                        st.pc = pc;
                        st.op = ins;
                        st.hits = 1;
                        break;
                    }
                    if (probe == 4095) {
                        g_opStats.pcFull = true;
                        break;
                    }
                }
            }
#endif
#if YR_SCRIPT_THREADED
            goto* OP_TABLE[ins.op];
            {
#else
            switch (Op(ins.op)) {
#endif
                YR_OP(NOP): YR_NEXT;
                YR_OP(BREAK): {
                    if (hook_) { hook_(hookUser_, *this, m, fr->func, pc); }
                    bool found = false;
                    for (const ScriptModule::Break& b : m.breaks_) {
                        if (b.func == fr->func && b.pc == pc) {
                            ins = b.original;
                            found = true;
                            break;
                        }
                    }
                    if (!found) { YR_NEXT; }
                    goto redispatch;
                }
                YR_OP(MOV): fp[ins.a] = fp[ins.b]; YR_NEXT;
                YR_OP(MOVN): std::memmove(fp + ins.a, fp + ins.b, size_t(ins.c) * 8); YR_NEXT;
                YR_OP(LOADI): fp[ins.a] = uint32_t(ins.b) | (uint32_t(ins.c) << 16); YR_NEXT;
                YR_OP(LOADK): fp[ins.a] = m.constants_[uint32_t(ins.b) | (uint32_t(ins.c) << 16)]; YR_NEXT;
                YR_OP(LOADKN): std::memcpy(fp + ins.a, m.constants_.data() + ins.b, size_t(ins.c) * 8); YR_NEXT;

                YR_OP(ADD_I32): YR_BIN(rdU32, wrU32, x + y)
                YR_OP(SUB_I32): YR_BIN(rdU32, wrU32, x - y)
                YR_OP(MUL_I32): YR_BIN(rdU32, wrU32, x * y)
                YR_OP(DIV_I32): YR_BIN(rdI32, wrU32, uint32_t(::yr::scripting::div(x, y)))
                YR_OP(MOD_I32): YR_BIN(rdI32, wrU32, uint32_t(::yr::scripting::mod(x, y)))
                YR_OP(DIV_U32): YR_BIN(rdU32, wrU32, y == 0 ? 0u : x / y)
                YR_OP(MOD_U32): YR_BIN(rdU32, wrU32, y == 0 ? x : x % y)
                YR_OP(AND_I32): YR_BIN(rdU32, wrU32, x & y)
                YR_OP(OR_I32): YR_BIN(rdU32, wrU32, x | y)
                YR_OP(XOR_I32): YR_BIN(rdU32, wrU32, x ^ y)
                YR_OP(SHL_I32): YR_BIN(rdU32, wrU32, x << (y & 31))
                YR_OP(SHR_I32): YR_BIN(rdI32, wrU32, uint32_t(x >> (y & 31)))
                YR_OP(SHR_U32): YR_BIN(rdU32, wrU32, x >> (y & 31))
                YR_OP(NEG_I32): wrU32(fp, ins.a, 0u - rdU32(fp, ins.b)); YR_NEXT;
                YR_OP(NOT_I32): wrU32(fp, ins.a, ~rdU32(fp, ins.b)); YR_NEXT;
                YR_OP(EQ_I32): YR_BIN(rdU32, wrBool, x == y)
                YR_OP(NE_I32): YR_BIN(rdU32, wrBool, x != y)
                YR_OP(LT_I32): YR_BIN(rdI32, wrBool, x < y)
                YR_OP(LE_I32): YR_BIN(rdI32, wrBool, x <= y)
                YR_OP(LT_U32): YR_BIN(rdU32, wrBool, x < y)
                YR_OP(LE_U32): YR_BIN(rdU32, wrBool, x <= y)

                YR_OP(ADD_I64): YR_BIN(rdU64, wrU64, x + y)
                YR_OP(SUB_I64): YR_BIN(rdU64, wrU64, x - y)
                YR_OP(MUL_I64): YR_BIN(rdU64, wrU64, x * y)
                YR_OP(DIV_I64): YR_BIN(rdI64, wrU64, uint64_t(::yr::scripting::div(x, y)))
                YR_OP(MOD_I64): YR_BIN(rdI64, wrU64, uint64_t(::yr::scripting::mod(x, y)))
                YR_OP(DIV_U64): YR_BIN(rdU64, wrU64, y == 0 ? uint64_t(0) : x / y)
                YR_OP(MOD_U64): YR_BIN(rdU64, wrU64, y == 0 ? x : x % y)
                YR_OP(AND_I64): YR_BIN(rdU64, wrU64, x & y)
                YR_OP(OR_I64): YR_BIN(rdU64, wrU64, x | y)
                YR_OP(XOR_I64): YR_BIN(rdU64, wrU64, x ^ y)
                YR_OP(SHL_I64): YR_BIN(rdU64, wrU64, x << (y & 63))
                YR_OP(SHR_I64): YR_BIN(rdI64, wrU64, uint64_t(x >> (y & 63)))
                YR_OP(SHR_U64): YR_BIN(rdU64, wrU64, x >> (y & 63))
                YR_OP(NEG_I64): wrU64(fp, ins.a, uint64_t(0) - rdU64(fp, ins.b)); YR_NEXT;
                YR_OP(NOT_I64): wrU64(fp, ins.a, ~rdU64(fp, ins.b)); YR_NEXT;
                YR_OP(EQ_I64): YR_BIN(rdU64, wrBool, x == y)
                YR_OP(NE_I64): YR_BIN(rdU64, wrBool, x != y)
                YR_OP(LT_I64): YR_BIN(rdI64, wrBool, x < y)
                YR_OP(LE_I64): YR_BIN(rdI64, wrBool, x <= y)
                YR_OP(LT_U64): YR_BIN(rdU64, wrBool, x < y)
                YR_OP(LE_U64): YR_BIN(rdU64, wrBool, x <= y)

                YR_OP(ADD_F32): YR_BIN(rdF32, wrF32, x + y)
                YR_OP(SUB_F32): YR_BIN(rdF32, wrF32, x - y)
                YR_OP(MUL_F32): YR_BIN(rdF32, wrF32, x * y)
                YR_OP(DIV_F32): YR_BIN(rdF32, wrF32, x / y)
                YR_OP(NEG_F32): wrF32(fp, ins.a, -rdF32(fp, ins.b)); YR_NEXT;
                YR_OP(EQ_F32): YR_BIN(rdF32, wrBool, x == y)
                YR_OP(NE_F32): YR_BIN(rdF32, wrBool, x != y)
                YR_OP(LT_F32): YR_BIN(rdF32, wrBool, x < y)
                YR_OP(LE_F32): YR_BIN(rdF32, wrBool, x <= y)

                YR_OP(ADD_V2): YR_VEC(2, x[i] + y[i])
                YR_OP(SUB_V2): YR_VEC(2, x[i] - y[i])
                YR_OP(MUL_V2): YR_VEC(2, x[i] * y[i])
                YR_OP(DIV_V2): YR_VEC(2, x[i] / y[i])
                YR_OP(NEG_V2): YR_VNEG(2)
                YR_OP(SCALE_V2): YR_VSCALE(2)
                YR_OP(ADD_V3): YR_VEC(3, x[i] + y[i])
                YR_OP(SUB_V3): YR_VEC(3, x[i] - y[i])
                YR_OP(MUL_V3): YR_VEC(3, x[i] * y[i])
                YR_OP(DIV_V3): YR_VEC(3, x[i] / y[i])
                YR_OP(NEG_V3): YR_VNEG(3)
                YR_OP(SCALE_V3): YR_VSCALE(3)
                YR_OP(ADD_V4): YR_VEC(4, x[i] + y[i])
                YR_OP(SUB_V4): YR_VEC(4, x[i] - y[i])
                YR_OP(MUL_V4): YR_VEC(4, x[i] * y[i])
                YR_OP(DIV_V4): YR_VEC(4, x[i] / y[i])
                YR_OP(NEG_V4): YR_VNEG(4)
                YR_OP(SCALE_V4): YR_VSCALE(4)
                YR_OP(DIVS_V2): YR_VDIVS(2)
                YR_OP(DIVS_V3): YR_VDIVS(3)
                YR_OP(DIVS_V4): YR_VDIVS(4)
                YR_OP(QMUL): {
                    yr::quat q, r;
                    rdVec(fp, ins.b, q.entry, 4);
                    rdVec(fp, ins.c, r.entry, 4);
                    const yr::quat qr = q * r;
                    wrVec(fp, ins.a, qr.entry, 4);
                    YR_NEXT;
                }
                YR_OP(QROT): {
                    yr::quat q;
                    float v[4];
                    rdVec(fp, ins.b, q.entry, 4);
                    rdVec(fp, ins.c, v, 3);
                    const yr::vec3 r = q.rotate(yr::vec3(v[0], v[1], v[2]));
                    const float o[3] = { r.x, r.y, r.z };
                    wrVec(fp, ins.a, o, 3);
                    YR_NEXT;
                }

                YR_OP(NOT_B): wrBool(fp, ins.a, !rdBool(fp, ins.b)); YR_NEXT;

                YR_OP(I32_F32): wrF32(fp, ins.a, float(rdI32(fp, ins.b))); YR_NEXT;
                YR_OP(U32_F32): wrF32(fp, ins.a, float(rdU32(fp, ins.b))); YR_NEXT;
                YR_OP(I64_F32): wrF32(fp, ins.a, float(rdI64(fp, ins.b))); YR_NEXT;
                YR_OP(U64_F32): wrF32(fp, ins.a, float(rdU64(fp, ins.b))); YR_NEXT;
                YR_OP(F32_I32): wrU32(fp, ins.a, uint32_t(::yr::scripting::toInt32(rdF32(fp, ins.b)))); YR_NEXT;
                YR_OP(F32_U32): wrU32(fp, ins.a, ::yr::scripting::toUint32(rdF32(fp, ins.b))); YR_NEXT;
                YR_OP(F32_I64): wrU64(fp, ins.a, uint64_t(::yr::scripting::toInt64(rdF32(fp, ins.b)))); YR_NEXT;
                YR_OP(F32_U64): wrU64(fp, ins.a, ::yr::scripting::toUint64(rdF32(fp, ins.b))); YR_NEXT;
                YR_OP(I32_I64): wrU64(fp, ins.a, uint64_t(int64_t(rdI32(fp, ins.b)))); YR_NEXT;
                YR_OP(U32_U64): wrU64(fp, ins.a, uint64_t(rdU32(fp, ins.b))); YR_NEXT;
                YR_OP(I64_I32): wrU32(fp, ins.a, uint32_t(rdU64(fp, ins.b))); YR_NEXT;
                YR_OP(SEXT8): wrU32(fp, ins.a, uint32_t(int32_t(int8_t(uint8_t(fp[ins.b]))))); YR_NEXT;
                YR_OP(ZEXT8): wrU32(fp, ins.a, uint32_t(uint8_t(fp[ins.b]))); YR_NEXT;
                YR_OP(SEXT16): wrU32(fp, ins.a, uint32_t(int32_t(int16_t(uint16_t(fp[ins.b]))))); YR_NEXT;
                YR_OP(ZEXT16): wrU32(fp, ins.a, uint32_t(uint16_t(fp[ins.b]))); YR_NEXT;

                YR_OP(ADDR): wrPtr(fp, ins.a, fp + ins.b); YR_NEXT;
                YR_OP(PADD): wrPtr(fp, ins.a, static_cast<char*>(rdPtr(fp, ins.b)) + ins.c); YR_NEXT;
                YR_OP(LD_I8): {
                    int8_t v;
                    std::memcpy(&v, static_cast<char*>(rdPtr(fp, ins.b)) + ins.c, 1);
                    wrU64(fp, ins.a, uint64_t(int64_t(v)));
                    YR_NEXT;
                }
                YR_OP(LD_U8): {
                    uint8_t v;
                    std::memcpy(&v, static_cast<char*>(rdPtr(fp, ins.b)) + ins.c, 1);
                    wrU64(fp, ins.a, v);
                    YR_NEXT;
                }
                YR_OP(LD_I16): {
                    int16_t v;
                    std::memcpy(&v, static_cast<char*>(rdPtr(fp, ins.b)) + ins.c, 2);
                    wrU64(fp, ins.a, uint64_t(int64_t(v)));
                    YR_NEXT;
                }
                YR_OP(LD_U16): {
                    uint16_t v;
                    std::memcpy(&v, static_cast<char*>(rdPtr(fp, ins.b)) + ins.c, 2);
                    wrU64(fp, ins.a, v);
                    YR_NEXT;
                }
                YR_OP(LD_32): {
                    uint32_t v;
                    std::memcpy(&v, static_cast<char*>(rdPtr(fp, ins.b)) + ins.c, 4);
                    wrU64(fp, ins.a, v);
                    YR_NEXT;
                }
                YR_OP(LD_64): std::memcpy(fp + ins.a, static_cast<char*>(rdPtr(fp, ins.b)) + ins.c, 8); YR_NEXT;
                YR_OP(ST_8): std::memcpy(static_cast<char*>(rdPtr(fp, ins.a)) + ins.c, fp + ins.b, 1); YR_NEXT;
                YR_OP(ST_16): std::memcpy(static_cast<char*>(rdPtr(fp, ins.a)) + ins.c, fp + ins.b, 2); YR_NEXT;
                YR_OP(ST_32): std::memcpy(static_cast<char*>(rdPtr(fp, ins.a)) + ins.c, fp + ins.b, 4); YR_NEXT;
                YR_OP(ST_64): std::memcpy(static_cast<char*>(rdPtr(fp, ins.a)) + ins.c, fp + ins.b, 8); YR_NEXT;
                YR_OP(LDB): {
                    const uint32_t n = slotsOf(ins.c);
                    fp[ins.a + n - 1] = 0;
                    std::memmove(fp + ins.a, rdPtr(fp, ins.b), ins.c);
                    YR_NEXT;
                }
                YR_OP(STB): std::memmove(rdPtr(fp, ins.a), fp + ins.b, ins.c); YR_NEXT;

                YR_OP(VCONSTRUCT): {
                    void* p = rdPtr(fp, ins.a);
                    // 빈 자리는 앞 셈에 넣지 않음(쓰레기).
                    YR_CHARGE_BEGIN(ins.c, nullptr, nullptr);
                    values.construct(ins.c, p);
                    YR_CHARGE_END(ins.c, p, nullptr)
                    YR_NEXT;
                }
                YR_OP(VCOPY): {
                    void* p = rdPtr(fp, ins.a);
                    void* q = rdPtr(fp, ins.b);
                    // 빈 자리 p 는 앞 셈에 넣지 않음(쓰레기).
                    YR_CHARGE_BEGIN(ins.c, q, nullptr);
                    values.copyConstruct(ins.c, p, q);
                    YR_CHARGE_END(ins.c, p, q)
                    YR_NEXT;
                }
                YR_OP(VMOVE): {
                    void* p = rdPtr(fp, ins.a);
                    void* q = rdPtr(fp, ins.b);
                    YR_CHARGE_BEGIN(ins.c, q, nullptr);
                    values.moveConstruct(ins.c, p, q);
                    YR_CHARGE_END(ins.c, p, q)
                    YR_NEXT;
                }
                YR_OP(VCOPY_ASSIGN): {
                    void* p = rdPtr(fp, ins.a);
                    void* q = rdPtr(fp, ins.b);
                    YR_CHARGE_BEGIN(ins.c, p, (p == q ? nullptr : q));
                    values.copyAssign(ins.c, p, q);
                    YR_CHARGE_END(ins.c, p, (p == q ? nullptr : q))
                    YR_NEXT;
                }
                YR_OP(VMOVE_ASSIGN): {
                    void* p = rdPtr(fp, ins.a);
                    void* q = rdPtr(fp, ins.b);
                    YR_CHARGE_BEGIN(ins.c, p, (p == q ? nullptr : q));
                    values.moveAssign(ins.c, p, q);
                    YR_CHARGE_END(ins.c, p, (p == q ? nullptr : q))
                    YR_NEXT;
                }
                YR_OP(VDESTROY): {
                    void* p = rdPtr(fp, ins.a);
                    if (budget && values.costly(ins.c)) { budget->used -= values.heap(ins.c, p); }
                    values.destroy(ins.c, p);
                    YR_NEXT;
                }

                YR_OP(STR_K): {
                    String* p = static_cast<String*>(rdPtr(fp, ins.a));
                    new (p) String(m.strings_[uint32_t(ins.b) | (uint32_t(ins.c) << 16)].view());
                    const uint16_t type = ScriptModuleBuilder::STRING;
                    YR_CHARGE_BEGIN(type, nullptr, nullptr);
                    YR_CHARGE_END(type, p, nullptr)
                    YR_NEXT;
                }
                YR_OP(STR_CAT): {
                    String* p = static_cast<String*>(rdPtr(fp, ins.a));
                    const String* x = static_cast<const String*>(rdPtr(fp, ins.b));
                    const String* y = static_cast<const String*>(rdPtr(fp, ins.c));
                    new (p) String(x->view() + y->view());
                    const uint16_t type = ScriptModuleBuilder::STRING;
                    YR_CHARGE_BEGIN(type, nullptr, nullptr);
                    YR_CHARGE_END(type, p, nullptr)
                    YR_NEXT;
                }
                YR_OP(STR_EQ): {
                    const String* x = static_cast<const String*>(rdPtr(fp, ins.b));
                    const String* y = static_cast<const String*>(rdPtr(fp, ins.c));
                    wrBool(fp, ins.a, x->view() == y->view());
                    YR_NEXT;
                }
                YR_OP(STR_LEN): wrU32(fp, ins.a, uint32_t(static_cast<const String*>(rdPtr(fp, ins.b))->size())); YR_NEXT;

                YR_OP(JMP): {
                    const int32_t rel = int32_t(uint32_t(ins.b) | (uint32_t(ins.c) << 16));
                    if (rel < 0) { YR_COUNT_STEP(); }
                    pc = uint32_t(int32_t(pc) + 1 + rel);
                    YR_DISPATCH;
                }
                YR_OP(JT):
                YR_OP(JF): {
                    if (rdBool(fp, ins.a) == (Op(ins.op) == Op::JT)) {
                        const int32_t rel = int32_t(uint32_t(ins.b) | (uint32_t(ins.c) << 16));
                        if (rel < 0) { YR_COUNT_STEP(); }
                        pc = uint32_t(int32_t(pc) + 1 + rel);
                        YR_DISPATCH;
                    }
                    YR_NEXT;
                }
#define YR_JUMP_IF(COND) \
                    if (COND) { \
                        const int32_t rel = int32_t(int16_t(ins.c)); \
                        if (rel < 0) { YR_COUNT_STEP(); } \
                        pc = uint32_t(int32_t(pc) + 1 + rel); \
                        YR_DISPATCH; \
                    } \
                    YR_NEXT;
                YR_OP(JLT_I32): YR_JUMP_IF(rdI32(fp, ins.a) < rdI32(fp, ins.b))
                YR_OP(JLE_I32): YR_JUMP_IF(rdI32(fp, ins.a) <= rdI32(fp, ins.b))
                YR_OP(JEQ_I32): YR_JUMP_IF(rdU32(fp, ins.a) == rdU32(fp, ins.b))
                YR_OP(JNE_I32): YR_JUMP_IF(rdU32(fp, ins.a) != rdU32(fp, ins.b))
                YR_OP(JLTI_I32): YR_JUMP_IF(rdI32(fp, ins.a) < int32_t(int16_t(ins.b)))
                YR_OP(JLEI_I32): YR_JUMP_IF(rdI32(fp, ins.a) <= int32_t(int16_t(ins.b)))
                YR_OP(JGTI_I32): YR_JUMP_IF(rdI32(fp, ins.a) > int32_t(int16_t(ins.b)))
                YR_OP(JGEI_I32): YR_JUMP_IF(rdI32(fp, ins.a) >= int32_t(int16_t(ins.b)))
                YR_OP(JEQI_I32): YR_JUMP_IF(rdI32(fp, ins.a) == int32_t(int16_t(ins.b)))
                YR_OP(JNEI_I32): YR_JUMP_IF(rdI32(fp, ins.a) != int32_t(int16_t(ins.b)))
#undef YR_JUMP_IF
                YR_OP(ADDI_I32): wrU32(fp, ins.a, rdU32(fp, ins.b) + uint32_t(int32_t(int16_t(ins.c)))); YR_NEXT;
                YR_OP(CALL): {
                    YR_COUNT_STEP();
                    const ScriptModule::Function& callee = m.functions_[ins.b];
                    if (limits.depth > 0 && frames_.size() >= limits.depth) {
                        why = ScriptStatus::DEPTH_LIMIT;
                        livePc = pc;
                        reportPc = pc;
                        goto abort;
                    }
                    const uint32_t base = fr->base + ins.a;
                    if (size_t(base) + callee.frameSlots > stackSlots_) {
                        why = ScriptStatus::STACK_LIMIT;
                        livePc = pc;
                        reportPc = pc;
                        goto abort;
                    }
                    fr->pc = pc;
                    Frame next;
                    next.func = ins.b;
                    next.pc = 0;
                    next.base = base;
                    frames_.pushBack(next);
                    fr = &frames_.back();
                    fn = &callee;
                    code = fn->code.data();
                    fp = stack_ + base;
                    if (fn->frameSlots > fn->paramSlots) {
                        std::memset(fp + fn->paramSlots, 0, size_t(fn->frameSlots - fn->paramSlots) * 8);
                    }
                    pc = 0;
                    YR_DISPATCH;
                }
                YR_OP(RET): {
                    if (fn->retType != VOID_TYPE && ins.a != 0) {
                        const uint16_t type = fn->retType;
                        if (values.costly(type)) {
                            const int64_t before = budget ? values.heap(type, fp + ins.a) : 0;
                            values.moveConstruct(type, fp, fp + ins.a);
                            values.destroy(type, fp + ins.a);
                            // 옮긴 뒤 부서진 자리는 셈에서 빠지고 칸 0 의 값만 남음.
                            if (budget) { budget->used += values.heap(type, fp) - before; }
                        }
                        else { std::memmove(fp, fp + ins.a, m.types_[type].size); }
                    }
                    if (frames_.size() == 1 && eachNext_) { goto nextEach; }   // callEach — 다음 부름은 루프 밖에서(아래)
                    frames_.popBack();
                    if (frames_.size() == 0) { return ScriptStatus::OK; }
                    fr = &frames_.back();
                    fn = &m.functions_[fr->func];
                    code = fn->code.data();
                    fp = stack_ + fr->base;
                    pc = fr->pc + 1;
                    YR_DISPATCH;
                }
                YR_OP(NCALL): {
                    YR_COUNT_STEP();
                    const ScriptModule::Native& n = m.natives_[ins.b];
                    uint64_t* base = fp + ins.a;
                    // 연결 함수가 파괴하는 비싼 인자의 힙은 셈에서 뺌, 반환값은 더함(엔진 안 할당은 세지 않음)
                    if (budget) {
                        for (const ScriptField& c : n.costlyArgs) { budget->used -= values.heap(c.type, base + c.offset); }
                    }
                    n.thunk(base);
                    if (!n.retPointer && n.retType != VOID_TYPE) {
                        YR_CHARGE_BEGIN(n.retType, nullptr, nullptr);
                        YR_CHARGE_END(n.retType, base, nullptr)
                    }
                    YR_NEXT;
                }
                YR_OP(NFIELD): {
                    void* o = rdPtr(fp, ins.b);
                    if (!o) {
                        why = ScriptStatus::NULL_ACCESS;
                        livePc = pc;
                        reportPc = pc;
                        goto abort;
                    }
                    wrPtr(fp, ins.a, m.fieldRefs_[ins.c].address(o));
                    YR_NEXT;
                }
                YR_OP(PCHECK):
                    if (!rdPtr(fp, ins.a)) {
                        why = ScriptStatus::NULL_ACCESS;
                        livePc = pc;
                        reportPc = pc;
                        goto abort;
                    }
                    YR_NEXT;
                YR_OP(PGET):
                YR_OP(PHAS): {
                    const ScriptPartBind& part = m.parts_[ins.c].bind;
                    void* o = (*part.get)(*part.context, *static_cast<const Entity*>(rdPtr(fp, ins.b)));
                    if (Op(ins.op) == Op::PHAS) {
                        wrBool(fp, ins.a, o != nullptr);
                        YR_NEXT;
                    }
                    if (!o) {
                        why = ScriptStatus::NULL_ACCESS;
                        livePc = pc;
                        reportPc = pc;
                        goto abort;
                    }
                    wrPtr(fp, ins.a, o);
                    YR_NEXT;
                }
                YR_OP(PATTACH):
                YR_OP(PREMOVE): {
                    // 붙이기·떼기는 엔진(저장소)이 정함 — 훅 안의 떼기는 해석 런타임이 훅 끝까지 값 소멸을 미룸(ScriptRuntime)
                    const ScriptPartBind& part = m.parts_[ins.c].bind;
                    const Entity& e = *static_cast<const Entity*>(rdPtr(fp, ins.a));
                    if (Op(ins.op) == Op::PATTACH) { (void)(*part.add)(*part.context, e); }
                    else if (*part.remove) { (*part.remove)(*part.context, e); }
                    YR_NEXT;
                }
#if !YR_SCRIPT_THREADED
                default: YR_UNREACHABLE();   // finish·load 가 모든 명령을 검사함
            }
            pc++;
        }
#else
            }
        }
#endif

    nextEach: {
        // callEach: 다음 부름 — call 과 같은 시작(단계·시간 새로 셈, 프레임 0 채움, 인자). next 동안은 부름 중이 아님.
        const ScriptNext next = eachNext_;
        eachNext_ = nullptr;
        running_ = false;
        uint64_t args[8];
        uint32_t argBytes = 0;
        const bool more = next(eachUser_, args, &argBytes);
        running_ = true;
        eachNext_ = next;
        if (!more) {
            frames_.popBack();
            return ScriptStatus::OK;
        }
        fn = &m.functions_[topFunc];
        if (argBytes > uint32_t(fn->paramSlots) * 8 || argBytes > sizeof(args)) { return ScriptStatus::BAD_CALL; }
        steps_ = 0;
#if YR_SCRIPT_OPSTATS
        g_opStats.calls++;
#endif
        if (limits.timeNs > 0) { start = TimePoint::now(); }
        // 인자 칸 + 나머지 0(바깥 프레임 칸은 그대로 다시 씀 — next 안의 부름이 frames_ 를 비웠으면 다시 놓음)
        const uint32_t argSlots = (argBytes + 7) / 8;
        for (uint32_t i = 0; i < argSlots; i++) { stack_[i] = args[i]; }
        if (argBytes & 7) { stack_[argSlots - 1] &= ~0ull >> (64 - 8 * (argBytes & 7)); }
        for (uint32_t i = argSlots, n = fn->frameSlots; i < n; i++) { stack_[i] = 0; }
        if (frames_.size() != 1) {
            Frame top;
            top.func = topFunc;
            frames_.clear();
            frames_.pushBack(top);
        }
        fr = &frames_.back();
        fr->pc = 0;
        code = fn->code.data();
        fp = stack_;
        pc = 0;
        goto enter;
    }

#undef YR_CHARGE_BEGIN
#undef YR_CHARGE_END
#undef YR_COUNT_STEP
#undef YR_BIN
#undef YR_VEC
#undef YR_VNEG
#undef YR_VSCALE
#undef YR_VDIVS
#undef YR_OP
#undef YR_NEXT
#undef YR_DISPATCH

    abort:
        unwind(m, why, livePc, reportPc, budget);
        return why;
    }

    void ScriptVm::unwind(const ScriptModule& m, ScriptStatus why, uint32_t livePc, uint32_t reportPc, ScriptBudget* budget) {
        const ScriptValues values(m);
        report_ = String("script: ") + statusText(why) + "\n";
        for (uint32_t i = uint32_t(frames_.size()); i-- > 0;) {
            const Frame& f = frames_[i];
            const ScriptModule::Function& fn = m.functions_[f.func];
            const bool inner = i + 1 == frames_.size();
            const uint32_t at = inner ? livePc : f.pc;
            const uint32_t shown = inner ? reportPc : f.pc;
            // 보고: 이름(파일:줄).
            uint32_t line = 0;
            uint32_t lo = 0, hi = uint32_t(fn.lines.size());
            while (lo < hi) {
                const uint32_t mid = (lo + hi) / 2;
                if (fn.lines[mid].pc <= shown) { lo = mid + 1; }
                else { hi = mid; }
            }
            if (lo > 0) { line = fn.lines[lo - 1].line; }
            char num[16];
            std::snprintf(num, sizeof(num), "%u", line);
            report_ += "  at ";
            report_ += fn.name.view();
            report_ += " (";
            if (fn.file < m.files_.size()) { report_ += m.files_[fn.file].view(); }
            report_ += ":";
            report_ += num;
            report_ += ")\n";
            // 생성 역순 파괴.
            uint64_t* fp = stack_ + f.base;
            for (uint32_t k = uint32_t(fn.live.size()); k-- > 0;) {
                const ScriptModule::Live& l = fn.live[k];
                if (l.begin <= at && at < l.end) {
                    if (budget) { budget->used -= values.heap(l.type, fp + l.slot); }
                    values.destroy(l.type, fp + l.slot);
                }
            }
        }
        frames_.clear();
        detail::logLine(report_.cStr(), LogLevel::FAILURE);
    }
}
