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

namespace yr {

    namespace {

        using Op = ScriptOpcode;
        constexpr uint16_t VOID_TYPE = 0xFFFF;

        // ---- 내장 String ops

        void strConstruct(void*, void* at) { new (at) String(); }
        void strCopyConstruct(void*, void* at, const void* from) { new (at) String(static_cast<const String*>(from)->view()); }
        void strMoveConstruct(void*, void* at, void* from) { new (at) String(static_cast<String&&>(*static_cast<String*>(from))); }
        void strCopyAssign(void*, void* at, const void* from) {
            String* d = static_cast<String*>(at);
            const String* s = static_cast<const String*>(from);
            if (d != s) { d->assign(s->view()); }
        }
        void strMoveAssign(void*, void* at, void* from) {
            String* d = static_cast<String*>(at);
            String* s = static_cast<String*>(from);
            if (d != s) { *d = static_cast<String&&>(*s); }
        }
        void strDestroy(void*, void* at) { static_cast<String*>(at)->~String(); }
        size_t strHeapBytes(void*, const void* at) {
            const String* s = static_cast<const String*>(at);
            return s->capacity() > 15 ? s->capacity() : 0;
        }

        const ScriptTypeOps STRING_OPS = { strConstruct, strCopyConstruct, strMoveConstruct, strCopyAssign, strMoveAssign, strDestroy, strHeapBytes };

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

    // ======================================================================== ScriptModule

    uint32_t ScriptModule::findFunction(StringView name) const {
        for (uint32_t i = 0; i < functions_.size(); i++) {
            if (functions_[i].name.view() == name) { return i; }
        }
        return ~0u;
    }

    bool ScriptModule::setBreak(uint32_t func, uint32_t pc, bool on) {
        if (!valid_ || func >= functions_.size() || pc >= functions_[func].code.size()) { return false; }
        uint32_t found = ~0u;
        for (uint32_t i = 0; i < breaks_.size(); i++) {
            if (breaks_[i].func == func && breaks_[i].pc == pc) {
                found = i;
                break;
            }
        }
        ScriptOp& at = functions_[func].code[pc];
        if (on) {
            if (found != ~0u) { return true; }
            Break b;
            b.func = func;
            b.pc = pc;
            b.original = at;
            breaks_.pushBack(b);
            at.op = uint16_t(Op::BREAK);
            return true;
        }
        if (found == ~0u) { return true; }
        at = breaks_[found].original;
        breaks_[found] = breaks_.back();
        breaks_.popBack();
        return true;
    }

    void ScriptModule::constructValue(uint16_t type, void* at) const { ScriptValues(*this).construct(type, at); }
    void ScriptModule::moveConstructValue(uint16_t type, void* at, void* from) const { ScriptValues(*this).moveConstruct(type, at, from); }
    void ScriptModule::destroyValue(uint16_t type, void* at) const { ScriptValues(*this).destroy(type, at); }
    int64_t ScriptModule::heapBytes(uint16_t type, const void* at) const { return ScriptValues(*this).heap(type, at); }

    // ---- 기기 캐시 바이트(save·load). 작은 끝 고정, 머리: "YRSB"·형식 판·명령 수·포인터 폭·본문 체크섬, 본문: 원본 해시부터.
    // 칸에 태그가 없어 검사(finish)는 포인터 칸이 정말 포인터인지 못 봄 — 깨진 바이트는 체크섬이 막음(검사는 그 위의 둘째 울타리).

    namespace {
        constexpr uint32_t CACHE_MAGIC = 0x42535259u;   // "YRSB"
        constexpr uint32_t CACHE_FORMAT = 5;   // 4: spec-57 JO2 최적화, 5: JO3 합친 명령(옛 캐시는 다시 컴파일)
        /// 머리 4 낱말 뒤 체크섬 자리(바이트).
        constexpr size_t CACHE_SUM_AT = 16;

        /// FNV-1a 64(본문 체크섬).
        uint64_t checksum(const uint8_t* p, size_t n) {
            uint64_t h = 1469598103934665603ull;
            for (size_t i = 0; i < n; i++) {
                h ^= p[i];
                h *= 1099511628211ull;
            }
            return h;
        }

        struct Writer {
            Array<uint8_t>* out;
            void bytes(const void* p, size_t n) {
                const uint8_t* b = static_cast<const uint8_t*>(p);
                for (size_t i = 0; i < n; i++) { out->pushBack(b[i]); }
            }
            void u16(uint16_t v) {
                const uint8_t b[2] = { uint8_t(v), uint8_t(v >> 8) };
                bytes(b, 2);
            }
            void u32(uint32_t v) {
                const uint8_t b[4] = { uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24) };
                bytes(b, 4);
            }
            void u64(uint64_t v) {
                u32(uint32_t(v));
                u32(uint32_t(v >> 32));
            }
            void str(const String& s) {
                u32(uint32_t(s.size()));
                bytes(s.data(), s.size());
            }
        };

        /// 읽다 모자라면 ok 가 false 가 되고 그 뒤로는 0 을 줌.
        struct Reader {
            const uint8_t* p;
            size_t left;
            bool ok = true;
            bool take(void* to, size_t n) {
                if (!ok || n > left) {
                    ok = false;
                    left = 0;
                    std::memset(to, 0, n);
                    return false;
                }
                std::memcpy(to, p, n);
                p += n;
                left -= n;
                return true;
            }
            uint16_t u16() {
                uint8_t b[2];
                take(b, 2);
                return uint16_t(b[0] | (b[1] << 8));
            }
            uint32_t u32() {
                uint8_t b[4];
                take(b, 4);
                return uint32_t(b[0]) | (uint32_t(b[1]) << 8) | (uint32_t(b[2]) << 16) | (uint32_t(b[3]) << 24);
            }
            uint64_t u64() {
                const uint64_t lo = u32();
                return lo | (uint64_t(u32()) << 32);
            }
            /// 개수: 남은 바이트를 넘는 수(한 항목이 최소 each 바이트)는 깨진 것으로 봄 — 큰 수로 메모리를 잡지 않게.
            uint32_t count(size_t each) {
                const uint32_t n = u32();
                if (ok && size_t(n) * each > left) {
                    ok = false;
                    left = 0;
                    return 0;
                }
                return n;
            }
            String str() {
                const uint32_t n = count(1);
                String s;
                if (!ok || n == 0) { return s; }
                s = String(StringView(reinterpret_cast<const char*>(p), n));
                p += n;
                left -= n;
                return s;
            }
        };
    }

    bool ScriptModule::save(Array<uint8_t>* out) const {
        out->clear();
        if (!valid_) { return false; }
        constexpr uint32_t builtins = ScriptModuleBuilder::BUILTIN_COUNT;
        for (uint32_t t = builtins; t < types_.size(); t++) {
            if (!types_[t].struct_ && types_[t].apiModule.empty()) { return false; }   // 손으로 만든 네이티브 타입은 이름으로 못 묶음
        }
        Writer w{ out };
        w.u32(CACHE_MAGIC);
        w.u32(CACHE_FORMAT);
        w.u32(uint32_t(Op::COUNT_));
        w.u32(uint32_t(sizeof(void*)));
        w.u64(0);   // 체크섬 — 끝에서 채움
        w.u64(sourceHash_);
        w.u32(uint32_t(files_.size()));
        for (const String& f : files_) { w.str(f); }
        w.u32(uint32_t(types_.size() - builtins));
        for (uint32_t t = builtins; t < types_.size(); t++) {
            const Type& ty = types_[t];
            w.str(ty.apiModule);   // 비면 struct
            w.str(ty.name);
            w.u32(ty.size);
            w.u32(ty.align);
            w.u32(uint32_t(ty.fields.size()));
            for (const ScriptField& f : ty.fields) {
                w.u32(f.offset);
                w.u16(f.type);
            }
        }
        w.u32(uint32_t(natives_.size()));
        for (const Native& n : natives_) {
            w.str(n.module);
            w.str(n.owner);
            w.str(n.name);
            w.str(n.type);
            w.u16(n.argSlots);
            w.u16(n.retType);
            w.u16(n.retPointer ? 1 : 0);
            w.u32(uint32_t(n.costlyArgs.size()));
            for (const ScriptField& c : n.costlyArgs) {
                w.u32(c.offset);
                w.u16(c.type);
            }
        }
        w.u32(uint32_t(fieldRefs_.size()));
        for (const FieldRef& f : fieldRefs_) {
            w.str(f.module);
            w.str(f.owner);
            w.str(f.name);
        }
        w.u32(uint32_t(parts_.size()));
        for (const PartRef& p : parts_) {   // 스크립트 부품(module 빔)도 이름만
            w.str(p.module);
            w.str(p.name);
        }
        w.u32(uint32_t(constants_.size()));
        for (uint64_t k : constants_) { w.u64(k); }
        w.u32(uint32_t(strings_.size()));
        for (const String& k : strings_) { w.str(k); }
        w.u32(uint32_t(functions_.size()));
        for (uint32_t fi = 0; fi < functions_.size(); fi++) {
            const Function& f = functions_[fi];
            w.str(f.name);
            w.u32(f.file);
            w.u16(f.paramSlots);
            w.u16(f.frameSlots);
            w.u16(f.retType);
            w.u32(uint32_t(f.code.size()));
            for (uint32_t pc = 0; pc < f.code.size(); pc++) {
                ScriptOp o = f.code[pc];
                if (o.op == uint16_t(Op::BREAK)) {
                    for (const Break& b : breaks_) {
                        if (b.func == fi && b.pc == pc) { o = b.original; }
                    }
                }
                w.u16(o.op);
                w.u16(o.a);
                w.u16(o.b);
                w.u16(o.c);
            }
            w.u32(uint32_t(f.lines.size()));
            for (const Line& l : f.lines) {
                w.u32(l.pc);
                w.u32(l.line);
            }
            w.u32(uint32_t(f.live.size()));
            for (const Live& l : f.live) {
                w.u32(l.begin);
                w.u32(l.end);
                w.u16(l.slot);
                w.u16(l.type);
            }
        }
        w.u32(uint32_t(partInfos_.size()));
        for (const ScriptPartInfo& pi : partInfos_) {
            w.str(pi.name);
            w.u16(pi.type);
            w.u32(pi.size);
            w.u32(pi.align);
            w.u32(pi.init);
            w.u32(pi.update);
            w.u32(pi.onReady);
            w.u32(pi.onDestroy);
            w.u32(pi.onReload);
            w.u32(uint32_t(pi.fields.size()));
            for (const ScriptPartField& f : pi.fields) {
                w.str(f.name);
                w.u32(f.offset);
                w.u16(f.type);
                w.u16(uint16_t(f.kind));
                w.u32(uint32_t(f.oldNames.size()));
                for (const String& o : f.oldNames) { w.str(o); }
                w.u32(uint32_t(f.enumNames.size()));
                for (uint32_t k = 0; k < f.enumNames.size(); k++) {
                    w.str(f.enumNames[k]);
                    w.u64(uint64_t(f.enumValues[k]));
                }
            }
        }
        const uint64_t sum = checksum(out->data() + CACHE_SUM_AT + 8, out->size() - CACHE_SUM_AT - 8);
        for (uint32_t i = 0; i < 8; i++) { (*out)[CACHE_SUM_AT + i] = uint8_t(sum >> (i * 8)); }
        return true;
    }

    bool ScriptModule::load(const uint8_t* bytes, size_t size, const ScriptApi* api) {
        *this = ScriptModule();
        Reader r{ bytes, size };
        if (r.u32() != CACHE_MAGIC || r.u32() != CACHE_FORMAT || r.u32() != uint32_t(Op::COUNT_) || r.u32() != uint32_t(sizeof(void*)) || !r.ok) {
            return false;
        }
        const uint64_t sum = r.u64();
        if (!r.ok || checksum(r.p, r.left) != sum) { return false; }
        ScriptModuleBuilder b;
        b.setSourceHash(r.u64());
        const uint32_t files = r.count(4);
        for (uint32_t i = 0; i < files && r.ok; i++) {
            const String f = r.str();
            if (b.file(f.view()) != i) { return false; }   // 겹친 이름(save 는 겹침 없이 씀)
        }
        const uint32_t types = r.count(20);
        Array<ScriptField> fields;
        for (uint32_t i = 0; i < types && r.ok; i++) {
            const String module = r.str();
            const String name = r.str();
            const uint32_t tsize = r.u32(), align = r.u32();
            const uint32_t n = r.count(6);
            fields.clear();
            for (uint32_t k = 0; k < n && r.ok; k++) {
                ScriptField f;
                f.offset = r.u32();
                f.type = r.u16();
                fields.pushBack(f);
            }
            if (!r.ok) { return false; }
            if (module.empty()) {
                b.structType(name.view(), tsize, align, fields.data(), uint32_t(fields.size()));
                continue;
            }
            // 엔진 타입: 이름으로 다시 묶음, 크기·정렬이 그대로여야 함(바이트코드의 칸 배치)
            const ScriptApiType* t = api ? api->findType(module.view(), name.view()) : nullptr;
            if (!t || t->size != tsize || t->align != align || n != 0) { return false; }
            if (b.apiType(module.view(), *t) != ScriptModuleBuilder::BUILTIN_COUNT + i) { return false; }
        }
        const uint32_t natives = r.count(30);
        for (uint32_t i = 0; i < natives && r.ok; i++) {
            const String module = r.str(), owner = r.str(), name = r.str(), type = r.str();
            const uint16_t argSlots = r.u16(), retType = r.u16(), retPointer = r.u16();
            const uint32_t n = r.count(6);
            fields.clear();
            for (uint32_t k = 0; k < n && r.ok; k++) {
                ScriptField f;
                f.offset = r.u32();
                f.type = r.u16();
                fields.pushBack(f);
            }
            if (!r.ok) { return false; }
            const ScriptApiFunction* f = api ? api->findFunction(module.view(), owner.view(), name.view(), type.view()) : nullptr;
            if (!f) { return false; }
            b.native(module.view(), *f, argSlots, retType, retPointer != 0, fields.data(), uint32_t(fields.size()));
        }
        const uint32_t fieldRefs = r.count(12);
        for (uint32_t i = 0; i < fieldRefs && r.ok; i++) {
            const String module = r.str(), owner = r.str(), name = r.str();
            const ScriptApiField* f = api && r.ok ? api->findField(module.view(), owner.view(), name.view()) : nullptr;
            if (!f) { return false; }
            b.field(module.view(), *f);
        }
        const uint32_t parts = r.count(8);
        for (uint32_t i = 0; i < parts && r.ok; i++) {
            const String module = r.str(), name = r.str();
            if (!r.ok) { return false; }
            if (module.empty()) {
                b.part(module.view(), name.view(), ScriptPartBind::unbound());   // 같은 단위의 스크립트 부품 — 단위가 묶음
                continue;
            }
            const ScriptApiType* t = api ? api->findType(module.view(), name.view()) : nullptr;
            ScriptPartBind bind;
            if (!t || !api->findPart(*t, &bind)) { return false; }
            b.part(module.view(), name.view(), bind);
        }
        const uint32_t constants = r.count(8);
        for (uint32_t i = 0; i < constants && r.ok; i++) { b.constant(r.u64()); }
        const uint32_t strings = r.count(4);
        for (uint32_t i = 0; i < strings && r.ok; i++) { b.string(r.str().view()); }
        const uint32_t functions = r.count(18);
        for (uint32_t fi = 0; fi < functions && r.ok; fi++) {
            const String name = r.str();
            const uint32_t file = r.u32();
            const uint16_t params = r.u16(), frame = r.u16(), ret = r.u16();
            const uint32_t func = b.function(name.view(), file, params, frame, ret);
            const uint32_t codeCount = r.count(8);
            Array<ScriptOp> code;
            for (uint32_t pc = 0; pc < codeCount && r.ok; pc++) {
                ScriptOp o;
                o.op = r.u16();
                o.a = r.u16();
                o.b = r.u16();
                o.c = r.u16();
                code.pushBack(o);
            }
            const uint32_t lineCount = r.count(8);
            Array<Line> lines;
            for (uint32_t i = 0; i < lineCount && r.ok; i++) {
                Line l;
                l.pc = r.u32();
                l.line = r.u32();
                lines.pushBack(l);
            }
            if (!r.ok) { return false; }
            // 줄 표는 emit 이 다시 만듦: pc 마다 그 자리 줄로 붙이고, 다시 만든 표가 읽은 표와 같은지 맞댐.
            uint32_t li = 0, line = 0;
            for (uint32_t pc = 0; pc < code.size(); pc++) {
                while (li < lines.size() && lines[li].pc <= pc) { line = lines[li++].line; }
                if (code[pc].op == uint16_t(Op::BREAK)) { return false; }
                b.emit(func, Op(code[pc].op), code[pc].a, code[pc].b, code[pc].c, line);
            }
            const Function& made = b.m_.functions_[func];
            if (made.lines.size() != lines.size()) { return false; }
            for (uint32_t i = 0; i < lines.size(); i++) {
                if (made.lines[i].pc != lines[i].pc || made.lines[i].line != lines[i].line) { return false; }
            }
            const uint32_t liveCount = r.count(12);
            for (uint32_t i = 0; i < liveCount && r.ok; i++) {
                const uint32_t begin = r.u32(), end = r.u32();
                const uint16_t slot = r.u16(), type = r.u16();
                b.live(func, slot, type, begin, end);
            }
        }
        const uint32_t partInfos = r.count(34);
        for (uint32_t i = 0; i < partInfos && r.ok; i++) {
            ScriptPartInfo pi;
            pi.name = r.str();
            pi.type = r.u16();
            pi.size = r.u32();
            pi.align = r.u32();
            pi.init = r.u32();
            pi.update = r.u32();
            pi.onReady = r.u32();
            pi.onDestroy = r.u32();
            pi.onReload = r.u32();
            const uint32_t n = r.count(18);
            for (uint32_t k = 0; k < n && r.ok; k++) {
                ScriptPartField f;
                f.name = r.str();
                f.offset = r.u32();
                f.type = r.u16();
                f.kind = ScriptPartField::Kind(r.u16());
                const uint32_t olds = r.count(4);
                for (uint32_t o = 0; o < olds && r.ok; o++) { f.oldNames.pushBack(r.str()); }
                const uint32_t names = r.count(12);
                for (uint32_t e = 0; e < names && r.ok; e++) {
                    f.enumNames.pushBack(r.str());
                    f.enumValues.pushBack(int64_t(r.u64()));
                }
                pi.fields.pushBack(static_cast<ScriptPartField&&>(f));
            }
            b.partInfo(static_cast<ScriptPartInfo&&>(pi));
        }
        if (!r.ok || r.left != 0) { return false; }
        String why;
        if (!b.finish(this, &why)) {
            *this = ScriptModule();
            return false;
        }
        return true;
    }

    // ======================================================================== ScriptModuleBuilder

    ScriptModuleBuilder::ScriptModuleBuilder() {
        struct B {
            const char* name;
            uint32_t size, align;
        };
        static const B builtins[BUILTIN_COUNT] = {
            { "bool", 1, 1 }, { "int8_t", 1, 1 }, { "uint8_t", 1, 1 }, { "int16_t", 2, 2 }, { "uint16_t", 2, 2 },
            { "int32_t", 4, 4 }, { "uint32_t", 4, 4 }, { "int64_t", 8, 8 }, { "uint64_t", 8, 8 }, { "float", 4, 4 },
            { "vec2", 8, 4 }, { "vec3", 12, 4 }, { "vec4", 16, 16 }, { "quat", 16, 16 }, { "String", uint32_t(sizeof(String)), uint32_t(alignof(String)) },
        };
        for (uint32_t i = 0; i < BUILTIN_COUNT; i++) {
            ScriptModule::Type t;
            t.name = builtins[i].name;
            t.size = builtins[i].size;
            t.align = builtins[i].align;
            if (i == STRING) {
                t.ops = &STRING_OPS;
                t.costly = true;
            }
            m_.types_.pushBack(static_cast<ScriptModule::Type&&>(t));
        }
    }

    uint32_t ScriptModuleBuilder::file(StringView path) {
        for (uint32_t i = 0; i < m_.files_.size(); i++) {
            if (m_.files_[i].view() == path) { return i; }
        }
        m_.files_.pushBack(String(path));
        return uint32_t(m_.files_.size() - 1);
    }

    uint16_t ScriptModuleBuilder::nativeType(StringView name, uint32_t size, uint32_t align, const ScriptTypeOps* ops, void* user) {
        if (m_.types_.size() >= VOID) {
            failed_ = true;
            failReason_ = "too many types";
            return 0;
        }
        if (!ops || !ops->construct || !ops->copyConstruct || !ops->moveConstruct || !ops->copyAssign || !ops->moveAssign || !ops->destroy ||
            size == 0 || align == 0 || (align & (align - 1)) != 0) {
            failed_ = true;
            failReason_ = String("bad native type ") + name;
            return 0;
        }
        ScriptModule::Type t;
        t.name = String(name);
        t.size = size;
        t.align = align;
        t.ops = ops;
        t.user = user;
        t.costly = true;
        m_.types_.pushBack(static_cast<ScriptModule::Type&&>(t));
        return uint16_t(m_.types_.size() - 1);
    }

    uint16_t ScriptModuleBuilder::apiType(StringView module, const ScriptApiType& t) {
        for (uint32_t i = BUILTIN_COUNT; i < m_.types_.size(); i++) {
            if (m_.types_[i].apiModule == module && m_.types_[i].name == StringView(t.name)) { return uint16_t(i); }
        }
        if (m_.types_.size() >= VOID || t.size == 0 || t.align == 0 || (t.align & (t.align - 1)) != 0) {
            failed_ = true;
            failReason_ = String("bad api type ") + t.name;
            return 0;
        }
        ScriptModule::Type ty;
        ty.name = String(t.name);
        ty.apiModule = String(module);
        ty.size = t.size;
        ty.align = t.align;
        ty.ops = t.ops;
        ty.costly = t.ops != nullptr;
        m_.types_.pushBack(static_cast<ScriptModule::Type&&>(ty));
        return uint16_t(m_.types_.size() - 1);
    }

    uint32_t ScriptModuleBuilder::native(StringView module, const ScriptApiFunction& f, uint16_t argSlots, uint16_t retType, bool retPointer,
                                         const ScriptField* costlyArgs, uint32_t costlyCount) {
        ScriptModule::Native n;
        n.module = String(module);
        n.owner = String(f.owner);
        n.name = String(f.name);
        n.type = String(f.type);
        n.thunk = f.thunk;
        n.argSlots = argSlots;
        n.retType = retType;
        n.retPointer = retPointer;
        for (uint32_t i = 0; i < costlyCount; i++) { n.costlyArgs.pushBack(costlyArgs[i]); }
        if (!f.thunk) {
            failed_ = true;
            failReason_ = String("api function without thunk ") + f.name;
        }
        m_.natives_.pushBack(static_cast<ScriptModule::Native&&>(n));
        return uint32_t(m_.natives_.size() - 1);
    }

    uint32_t ScriptModuleBuilder::field(StringView module, const ScriptApiField& f) {
        for (uint32_t i = 0; i < m_.fieldRefs_.size(); i++) {
            const ScriptModule::FieldRef& r = m_.fieldRefs_[i];
            if (r.module == module && r.owner == StringView(f.owner) && r.name == StringView(f.name)) { return i; }
        }
        ScriptModule::FieldRef r;
        r.module = String(module);
        r.owner = String(f.owner);
        r.name = String(f.name);
        r.address = f.address;
        if (!f.address) {
            failed_ = true;
            failReason_ = String("api field without address ") + f.name;
        }
        m_.fieldRefs_.pushBack(static_cast<ScriptModule::FieldRef&&>(r));
        return uint32_t(m_.fieldRefs_.size() - 1);
    }

    namespace {
        void* unboundGetFn(void*, const Entity&) { return nullptr; }
        void unboundRemoveFn(void*, const Entity&) {}
        const ScriptPartGet UNBOUND_GET = &unboundGetFn;
        const ScriptPartAdd UNBOUND_ADD = &unboundGetFn;
        const ScriptPartRemove UNBOUND_REMOVE = &unboundRemoveFn;
        void* const UNBOUND_CONTEXT = nullptr;
    }

    ScriptPartBind ScriptPartBind::unbound() {
        ScriptPartBind b;
        b.get = &UNBOUND_GET;
        b.add = &UNBOUND_ADD;
        b.remove = &UNBOUND_REMOVE;
        b.context = &UNBOUND_CONTEXT;
        return b;
    }

    uint32_t ScriptModule::partRefCount() const { return uint32_t(parts_.size()); }
    StringView ScriptModule::partRefModule(uint32_t i) const { return parts_[i].module.view(); }
    StringView ScriptModule::partRefName(uint32_t i) const { return parts_[i].name.view(); }
    bool ScriptModule::bindPart(uint32_t i, const ScriptPartBind& bind) {
        if (i >= parts_.size() || !bind.get || !*bind.get || !bind.add || !*bind.add || !bind.remove || !bind.context) { return false; }
        parts_[i].bind = bind;
        return true;
    }

    uint32_t ScriptModuleBuilder::part(StringView module, StringView name, const ScriptPartBind& bind) {
        for (uint32_t i = 0; i < m_.parts_.size(); i++) {
            if (m_.parts_[i].module == module && m_.parts_[i].name == name) { return i; }
        }
        ScriptModule::PartRef r;
        r.module = String(module);
        r.name = String(name);
        r.bind = bind;
        if (!bind.get || !*bind.get || !bind.add || !*bind.add || !bind.remove || !bind.context) {
            failed_ = true;
            failReason_ = String("part without get/add ") + name;
        }
        m_.parts_.pushBack(static_cast<ScriptModule::PartRef&&>(r));
        return uint32_t(m_.parts_.size() - 1);
    }

    uint16_t ScriptModuleBuilder::structType(StringView name, uint32_t size, uint32_t align, const ScriptField* fields, uint32_t count) {
        if (m_.types_.size() >= VOID) {
            failed_ = true;
            failReason_ = "too many types";
            return 0;
        }
        bool ok = size > 0 && align > 0 && (align & (align - 1)) == 0 && size % align == 0;
        ScriptModule::Type t;
        t.name = String(name);
        t.size = size;
        t.align = align;
        t.struct_ = true;
        uint32_t end = 0;
        for (uint32_t i = 0; ok && i < count; i++) {
            const ScriptField& f = fields[i];
            if (f.type >= m_.types_.size()) {
                ok = false;
                break;
            }
            const ScriptModule::Type& ft = m_.types_[f.type];
            if (f.offset % ft.align != 0 || f.offset + ft.size > size || ft.align > align) {
                ok = false;
                break;
            }
            if (!ft.costly) { continue; }
            // 비싼 칸은 오프셋 순·겹침 없음(대입이 틈을 훑음).
            if (f.offset < end) {
                ok = false;
                break;
            }
            end = f.offset + ft.size;
            t.fields.pushBack(f);
            t.costly = true;
        }
        if (!ok) {
            failed_ = true;
            failReason_ = String("bad struct type ") + name;
            return 0;
        }
        m_.types_.pushBack(static_cast<ScriptModule::Type&&>(t));
        return uint16_t(m_.types_.size() - 1);
    }

    uint32_t ScriptModuleBuilder::constant(uint64_t raw) {
        m_.constants_.pushBack(raw);
        return uint32_t(m_.constants_.size() - 1);
    }

    uint32_t ScriptModuleBuilder::constants(const void* bytes, uint32_t size) {
        const uint32_t first = uint32_t(m_.constants_.size());
        for (uint32_t at = 0; at < size; at += 8) {
            uint64_t raw = 0;
            std::memcpy(&raw, static_cast<const char*>(bytes) + at, size - at < 8 ? size - at : 8);
            m_.constants_.pushBack(raw);
        }
        return first;
    }

    uint32_t ScriptModuleBuilder::string(StringView s) {
        m_.strings_.pushBack(String(s));
        return uint32_t(m_.strings_.size() - 1);
    }

    uint32_t ScriptModuleBuilder::function(StringView name, uint32_t file, uint16_t paramSlots, uint16_t frameSlots, uint16_t retType) {
        ScriptModule::Function f;
        f.name = String(name);
        f.file = file;
        f.paramSlots = paramSlots;
        f.frameSlots = frameSlots;
        f.retType = retType;
        m_.functions_.pushBack(static_cast<ScriptModule::Function&&>(f));
        return uint32_t(m_.functions_.size() - 1);
    }

    void ScriptModuleBuilder::setFrameSlots(uint32_t func, uint16_t frameSlots) {
        if (func >= m_.functions_.size()) {
            failed_ = true;
            failReason_ = "frame of missing function";
            return;
        }
        m_.functions_[func].frameSlots = frameSlots;
    }

    uint32_t ScriptModuleBuilder::emit(uint32_t func, ScriptOpcode op, uint16_t a, uint16_t b, uint16_t c, uint32_t line) {
        if (func >= m_.functions_.size()) {
            failed_ = true;
            failReason_ = "emit to missing function";
            return 0;
        }
        ScriptModule::Function& f = m_.functions_[func];
        const uint32_t pc = uint32_t(f.code.size());
        if (f.lines.size() == 0 || f.lines.back().line != line) {
            ScriptModule::Line l;
            l.pc = pc;
            l.line = line;
            f.lines.pushBack(l);
        }
        ScriptOp o;
        o.op = uint16_t(op);
        o.a = a;
        o.b = b;
        o.c = c;
        f.code.pushBack(o);
        return pc;
    }

    uint32_t ScriptModuleBuilder::emitImm(uint32_t func, ScriptOpcode op, uint16_t a, uint32_t imm, uint32_t line) {
        return emit(func, op, a, uint16_t(imm), uint16_t(imm >> 16), line);
    }

    void ScriptModuleBuilder::patchJump(uint32_t func, uint32_t pc, uint32_t target) {
        if (func >= m_.functions_.size() || pc >= m_.functions_[func].code.size()) {
            failed_ = true;
            failReason_ = "patch of missing jump";
            return;
        }
        const int32_t d = int32_t(target) - int32_t(pc + 1);
        const uint32_t rel = uint32_t(d);
        ScriptOp& o = m_.functions_[func].code[pc];
        if (o.op >= uint16_t(Op::JLT_I32) && o.op <= uint16_t(Op::JNEI_I32)) {
            // 합친 점프(JO3): 거리는 c 하나(부호 있는 16비트)
            if (d < -32768 || d > 32767) {
                failed_ = true;
                failReason_ = "short jump out of range";
                return;
            }
            o.c = uint16_t(int16_t(d));
            return;
        }
        o.b = uint16_t(rel);
        o.c = uint16_t(rel >> 16);
    }

    uint32_t ScriptModuleBuilder::here(uint32_t func) const {
        return func < m_.functions_.size() ? uint32_t(m_.functions_[func].code.size()) : 0;
    }

    void ScriptModuleBuilder::partInfo(ScriptPartInfo&& info) { m_.partInfos_.pushBack(static_cast<ScriptPartInfo&&>(info)); }

    void ScriptModuleBuilder::live(uint32_t func, uint16_t slot, uint16_t type, uint32_t begin, uint32_t end) {
        if (func >= m_.functions_.size()) {
            failed_ = true;
            failReason_ = "live of missing function";
            return;
        }
        ScriptModule::Live l;
        l.begin = begin;
        l.end = end;
        l.slot = slot;
        l.type = type;
        m_.functions_[func].live.pushBack(l);
    }

    // ======================================================================== 최적화(spec-57 JO2)

    namespace {
        /// 명령 하나가 프레임 칸에 하는 일. 범위는 [at, at + n).
        struct OpEffect {
            struct Range {
                uint32_t at = 0;
                uint32_t n = 0;
            };
            /// 칸 읽기 — 피연산자 셋 + 포인터로 읽는 프레임 칸 둘(JO2c).
            Range uses[5];
            uint32_t useCount = 0;
            /// 반드시 다 씀(피연산자 칸).
            Range def;
            /// 포인터로 반드시 다 쓰는 프레임 칸(생성 — JO2c). 살아 있음을 끊음.
            Range def2;
            /// 쓸 수도 있음(무엇을 쓰는지 모름 — 살아 있음을 끊지 않고, 복사 전파를 멈춤).
            Range clobber;
            /// 칸 하나를 읽는 피연산자 자리(1 = a, 2 = b, 4 = c) — 복사 전파가 다른 칸으로 바꿔도 되는 자리.
            uint32_t singles = 0;
            /// 칸 쓰기 말고는 아무 일 없고 중단도 없음(죽은 쓰기면 지움).
            bool pure = false;
            /// imm 거리로 가는 점프(JMP·JT·JF).
            bool jump = false;
            /// 다음 명령으로 이어짐.
            bool falls = true;
        };

        void useOf(OpEffect* e, uint32_t field, uint16_t at, uint32_t n) {
            OpEffect::Range r;
            r.at = at;
            r.n = n;
            e->uses[e->useCount++] = r;
            if (n == 1) { e->singles |= field; }
        }
        void defOf(OpEffect* e, uint16_t at, uint32_t n) {
            e->def.at = at;
            e->def.n = n;
        }

        /// 한 명령이 포인터(같은 덩이 안 ADDR 에서 온 — 가리키는 곳을 앎)로 닿는 프레임 칸(JO2c).
        struct MemX {
            OpEffect::Range use[2];
            uint32_t useCount = 0;
            OpEffect::Range def;
            OpEffect::Range clobber;
        };
        void hullInto(OpEffect::Range* into, OpEffect::Range r) {
            if (!r.n) { return; }
            if (!into->n) {
                *into = r;
                return;
            }
            const uint32_t lo = into->at < r.at ? into->at : r.at;
            const uint32_t hi = into->at + into->n > r.at + r.n ? into->at + into->n : r.at + r.n;
            into->at = lo;
            into->n = hi - lo;
        }
        void addMem(OpEffect* e, const MemX& x) {
            for (uint32_t u = 0; u < x.useCount; u++) { e->uses[e->useCount++] = x.use[u]; }
            e->def2 = x.def;
            hullInto(&e->clobber, x.clobber);
        }

    }

    /// 최적화가 모듈 안쪽(함수·연결 함수·타입 표)을 읽는 길(ScriptModule 의 friend).
    namespace {
        /// 거리를 c 하나(부호 있는 16비트)에 담는 합친 점프(JO3).
        inline bool isShortJump(uint16_t op) { return op >= uint16_t(Op::JLT_I32) && op <= uint16_t(Op::JNEI_I32); }
        inline bool isJump(uint16_t op) { return op == uint16_t(Op::JMP) || op == uint16_t(Op::JT) || op == uint16_t(Op::JF) || isShortJump(op); }
        inline int32_t jumpRel(const ScriptOp& o) {
            return isShortJump(o.op) ? int32_t(int16_t(o.c)) : int32_t(uint32_t(o.b) | (uint32_t(o.c) << 16));
        }
        /// 거리 쓰기 — 짧은 점프에 안 들면 false(그대로 둠).
        inline bool setJumpRel(ScriptOp* o, int64_t rel) {
            if (isShortJump(o->op)) {
                if (rel < -32768 || rel > 32767) { return false; }
                o->c = uint16_t(int16_t(rel));
                return true;
            }
            const uint32_t r = uint32_t(int32_t(rel));
            o->b = uint16_t(r);
            o->c = uint16_t(r >> 16);
            return true;
        }
        inline bool bitAt(const uint64_t* set, uint32_t s) { return (set[s >> 6] >> (s & 63)) & 1; }
        inline void setBit(uint64_t* set, uint32_t s) { set[s >> 6] |= uint64_t(1) << (s & 63); }
        inline void clearBit(uint64_t* set, uint32_t s) { set[s >> 6] &= ~(uint64_t(1) << (s & 63)); }
    }

    class ScriptOptimizer {
    public:
        static OpEffect effectOf(const ScriptModule& m, const ScriptModule::Function& fn, const ScriptOp& o) {
            const Array<ScriptModule::Native>& natives = m.natives_;
            const Array<ScriptModule::Function>& functions = m.functions_;
            const Array<ScriptModule::Type>& types = m.types_;
            OpEffect e;
            const uint32_t frame = fn.frameSlots;
            switch (Op(o.op)) {
                case Op::NOP: e.pure = true; break;
                // 칸 하나 둘 → 칸 하나
                case Op::ADD_I32: case Op::SUB_I32: case Op::MUL_I32: case Op::DIV_I32: case Op::MOD_I32: case Op::DIV_U32: case Op::MOD_U32:
                case Op::AND_I32: case Op::OR_I32: case Op::XOR_I32: case Op::SHL_I32: case Op::SHR_I32: case Op::SHR_U32:
                case Op::EQ_I32: case Op::NE_I32: case Op::LT_I32: case Op::LE_I32: case Op::LT_U32: case Op::LE_U32:
                case Op::ADD_I64: case Op::SUB_I64: case Op::MUL_I64: case Op::DIV_I64: case Op::MOD_I64: case Op::DIV_U64: case Op::MOD_U64:
                case Op::AND_I64: case Op::OR_I64: case Op::XOR_I64: case Op::SHL_I64: case Op::SHR_I64: case Op::SHR_U64:
                case Op::EQ_I64: case Op::NE_I64: case Op::LT_I64: case Op::LE_I64: case Op::LT_U64: case Op::LE_U64:
                case Op::ADD_F32: case Op::SUB_F32: case Op::MUL_F32: case Op::DIV_F32:
                case Op::EQ_F32: case Op::NE_F32: case Op::LT_F32: case Op::LE_F32:
                case Op::ADD_V2: case Op::SUB_V2: case Op::MUL_V2: case Op::DIV_V2: case Op::SCALE_V2: case Op::DIVS_V2:
                    useOf(&e, 2, o.b, 1);
                    useOf(&e, 4, o.c, 1);
                    defOf(&e, o.a, 1);
                    e.pure = true;
                    break;
                // 칸 하나 → 칸 하나
                case Op::NEG_I32: case Op::NOT_I32: case Op::NEG_I64: case Op::NOT_I64: case Op::NEG_F32: case Op::NEG_V2: case Op::NOT_B:
                case Op::I32_F32: case Op::U32_F32: case Op::I64_F32: case Op::U64_F32: case Op::F32_I32: case Op::F32_U32: case Op::F32_I64:
                case Op::F32_U64: case Op::I32_I64: case Op::U32_U64: case Op::I64_I32: case Op::SEXT8: case Op::ZEXT8: case Op::SEXT16:
                case Op::ZEXT16: case Op::MOV: case Op::PADD:
                    useOf(&e, 2, o.b, 1);
                    defOf(&e, o.a, 1);
                    e.pure = true;
                    break;
                // vec3·vec4·quat(칸 둘)
                case Op::ADD_V3: case Op::SUB_V3: case Op::MUL_V3: case Op::DIV_V3: case Op::ADD_V4: case Op::SUB_V4: case Op::MUL_V4:
                case Op::DIV_V4: case Op::QMUL: case Op::QROT:
                    useOf(&e, 2, o.b, 2);
                    useOf(&e, 4, o.c, 2);
                    defOf(&e, o.a, 2);
                    e.pure = true;
                    break;
                case Op::NEG_V3: case Op::NEG_V4:
                    useOf(&e, 2, o.b, 2);
                    defOf(&e, o.a, 2);
                    e.pure = true;
                    break;
                case Op::SCALE_V3: case Op::DIVS_V3: case Op::SCALE_V4: case Op::DIVS_V4:
                    useOf(&e, 2, o.b, 2);
                    useOf(&e, 4, o.c, 1);
                    defOf(&e, o.a, 2);
                    e.pure = true;
                    break;
                case Op::MOVN:
                    useOf(&e, 2, o.b, o.c);
                    defOf(&e, o.a, o.c);
                    e.pure = true;
                    break;
                case Op::LOADI: case Op::LOADK: case Op::ADDR:
                    defOf(&e, o.a, 1);
                    e.pure = true;
                    break;
                case Op::LOADKN:
                    defOf(&e, o.a, o.c);
                    e.pure = true;
                    break;
                // 메모리(포인터 칸) — 프레임 칸은 ADDR 로 나간 것만 닿고 그 칸은 손대지 않음
                case Op::LD_I8: case Op::LD_U8: case Op::LD_I16: case Op::LD_U16: case Op::LD_32: case Op::LD_64:
                case Op::NFIELD: case Op::PGET: case Op::PHAS: case Op::STR_LEN:
                    useOf(&e, 2, o.b, 1);
                    defOf(&e, o.a, 1);
                    break;
                case Op::LDB:
                    useOf(&e, 2, o.b, 1);
                    defOf(&e, o.a, slotsOf(o.c));
                    break;
                case Op::ST_8: case Op::ST_16: case Op::ST_32: case Op::ST_64: case Op::VCOPY: case Op::VMOVE: case Op::VCOPY_ASSIGN:
                case Op::VMOVE_ASSIGN:
                    useOf(&e, 1, o.a, 1);
                    useOf(&e, 2, o.b, 1);
                    break;
                case Op::STB:
                    useOf(&e, 1, o.a, 1);
                    useOf(&e, 2, o.b, slotsOf(o.c));
                    break;
                case Op::VCONSTRUCT: case Op::VDESTROY: case Op::STR_K: case Op::PCHECK: case Op::PATTACH: case Op::PREMOVE:
                    useOf(&e, 1, o.a, 1);
                    break;
                case Op::STR_CAT:
                    useOf(&e, 1, o.a, 1);
                    useOf(&e, 2, o.b, 1);
                    useOf(&e, 4, o.c, 1);
                    break;
                case Op::STR_EQ:
                    useOf(&e, 2, o.b, 1);
                    useOf(&e, 4, o.c, 1);
                    defOf(&e, o.a, 1);
                    break;
                case Op::JMP:
                    e.jump = true;
                    e.falls = false;
                    break;
                case Op::JT: case Op::JF:
                case Op::JLTI_I32: case Op::JLEI_I32: case Op::JGTI_I32: case Op::JGEI_I32: case Op::JEQI_I32: case Op::JNEI_I32:
                    useOf(&e, 1, o.a, 1);
                    e.jump = true;
                    break;
                case Op::JLT_I32: case Op::JLE_I32: case Op::JEQ_I32: case Op::JNE_I32:
                    useOf(&e, 1, o.a, 1);
                    useOf(&e, 2, o.b, 1);
                    e.jump = true;
                    break;
                case Op::ADDI_I32:
                    useOf(&e, 2, o.b, 1);
                    defOf(&e, o.a, 1);
                    e.pure = true;
                    break;
                case Op::RET:
                    if (fn.retType != ScriptModuleBuilder::VOID && fn.retType < types.size()) { useOf(&e, 0, o.a, slotsOf(types[fn.retType].size)); }
                    e.falls = false;
                    break;
                case Op::CALL:
                    // 부른 함수의 프레임이 a 위를 덮음(칸 수는 그 몸을 다 지은 뒤에야 앎 — 프레임 끝까지로 봄)
                    if (o.b < functions.size()) { useOf(&e, 0, o.a, functions[o.b].paramSlots); }
                    e.clobber.at = o.a;
                    e.clobber.n = frame > o.a ? frame - o.a : 0;
                    break;
                case Op::NCALL: {
                    uint32_t n = 1;
                    if (o.b < natives.size()) {
                        const ScriptModule::Native& nt = natives[o.b];
                        useOf(&e, 0, o.a, nt.argSlots);
                        const uint32_t ret = nt.retPointer ? 1 : nt.retType == ScriptModuleBuilder::VOID || nt.retType >= types.size()
                                                                     ? 0 : slotsOf(types[nt.retType].size);
                        n = nt.argSlots > ret ? nt.argSlots : ret;
                    }
                    e.clobber.at = o.a;
                    e.clobber.n = n;
                    break;
                }
                default:
                    // 모르는 명령(BREAK 등) — 모두 읽고 모두 쓸 수 있음
                    useOf(&e, 0, 0, frame);
                    e.clobber.at = 0;
                    e.clobber.n = frame;
                    break;
            }
            return e;
        }

        /// pc i 의 ADDR 이 가리키는 프레임 값이 차지하는 칸 수 — 그 포인터 쓰임(V* 타입·String·LD/ST 자리·Entity, PADD 를 거쳐도)에서
        /// 잼. 모르는 쓰임(NCALL·CALL 인자·MOV·NFIELD …)이 있으면 widest(모듈에서 가장 큰 타입).
        static uint32_t addrExtent(const ScriptModule& m, const ScriptModule::Function& f, uint32_t i, uint32_t widest) {
            struct Ptr {
                uint32_t slot;
                uint32_t offset;
                uint32_t from;
            };
            Ptr ptrs[8];
            uint32_t count = 1;
            ptrs[0] = Ptr{ f.code[i].a, 0, i + 1 };
            uint32_t extent = 1;
            const uint32_t stringSlots = ScriptModuleBuilder::STRING < m.types_.size() ? slotsOf(m.types_[ScriptModuleBuilder::STRING].size) : widest;
            const uint32_t entitySlots = slotsOf(uint32_t(sizeof(Entity)));
            for (uint32_t k = 0; k < count; k++) {
                const Ptr p = ptrs[k];
                for (uint32_t j = p.from; j < f.code.size(); j++) {
                    const ScriptOp& o = f.code[j];
                    const OpEffect e = effectOf(m, f, o);
                    uint32_t need = 0;
                    bool unknown = false;
                    bool used = false;
                    for (uint32_t u = 0; u < e.useCount; u++) {
                        const OpEffect::Range& r = e.uses[u];
                        if (p.slot >= r.at && p.slot < r.at + r.n) { used = true; }
                    }
                    if (used) {
                        const uint32_t typeSlots = o.c < m.types_.size() ? slotsOf(m.types_[o.c].size) : widest;
                        switch (Op(o.op)) {
                            case Op::VCONSTRUCT: case Op::VCOPY: case Op::VMOVE: case Op::VCOPY_ASSIGN: case Op::VMOVE_ASSIGN: case Op::VDESTROY:
                                need = typeSlots;
                                break;
                            case Op::STR_K: case Op::STR_CAT: case Op::STR_EQ: case Op::STR_LEN: need = stringSlots; break;
                            case Op::LD_I8: case Op::LD_U8: need = slotsOf(o.c + 1); break;
                            case Op::LD_I16: case Op::LD_U16: need = slotsOf(o.c + 2); break;
                            case Op::LD_32: need = slotsOf(o.c + 4); break;
                            case Op::LD_64: need = slotsOf(o.c + 8); break;
                            case Op::LDB: need = slotsOf(o.c); break;
                            case Op::ST_8: case Op::ST_16: case Op::ST_32: case Op::ST_64: case Op::STB:
                                if (o.b == p.slot) { unknown = true; }   // 포인터 값을 메모리에 씀 — 나감
                                else {
                                    const uint32_t w = Op(o.op) == Op::ST_8 ? 1 : Op(o.op) == Op::ST_16 ? 2 : Op(o.op) == Op::ST_32 ? 4 : 8;
                                    need = Op(o.op) == Op::STB ? slotsOf(o.c) : slotsOf(o.c + w);
                                }
                                break;
                            case Op::PGET: case Op::PHAS: case Op::PATTACH: case Op::PREMOVE: need = entitySlots; break;
                            case Op::PCHECK: case Op::JT: case Op::JF: break;   // 값만 봄
                            case Op::JLT_I32: case Op::JLE_I32: case Op::JEQ_I32: case Op::JNE_I32: case Op::JLTI_I32: case Op::JLEI_I32:
                            case Op::JGTI_I32: case Op::JGEI_I32: case Op::JEQI_I32: case Op::JNEI_I32: break;
                            case Op::PADD:
                                if (count < 8) { ptrs[count++] = Ptr{ o.a, p.offset + o.c, j + 1 }; }
                                else { unknown = true; }
                                break;
                            default: unknown = true; break;
                        }
                    }
                    if (unknown) { return widest; }
                    if (need) {
                        // PADD 로 더한 바이트 + 쓰임이 닿는 칸(need 는 그 포인터에서 센 칸 수)
                        const uint32_t total = (p.offset + need * 8 + 7) / 8;
                        if (total > extent) { extent = total; }
                    }
                    const bool hitsDef = e.def.n && p.slot >= e.def.at && p.slot < e.def.at + e.def.n;
                    const bool hitsClobber = e.clobber.n && p.slot >= e.clobber.at && p.slot < e.clobber.at + e.clobber.n;
                    if (hitsDef || hitsClobber) { break; }
                }
            }
            return extent;
        }
        /// 살아 있음(뒤로, 고정점까지) — liveOut[i] = 다음 명령들의 in 합, in[i] = 쓰임 ∪ (liveOut[i] − 씀). 칸 집합은 words 개 u64.
        static void liveness(const ScriptModule::Function& f, const Array<OpEffect>& effects, uint32_t words, Array<uint64_t>* liveOutP,
                             Array<uint64_t>* inP) {
            const uint32_t n = uint32_t(f.code.size());
            const uint32_t frame = f.frameSlots;
            Array<uint64_t>& liveOut = *liveOutP;
            Array<uint64_t>& in = *inP;
            liveOut.clear();
            liveOut.resize(size_t(n) * words);
            in.clear();
            in.resize(size_t(n + 1) * words);
            for (bool moving = true; moving;) {
                moving = false;
                for (uint32_t i = n; i-- > 0;) {
                    const OpEffect& e = effects[i];
                    uint64_t* out = liveOut.data() + size_t(i) * words;
                    if (e.falls) {
                        for (uint32_t w = 0; w < words; w++) { out[w] |= in[size_t(i + 1) * words + w]; }
                    }
                    if (e.jump) {
                        const int64_t t = int64_t(i) + 1 + jumpRel(f.code[i]);
                        if (t >= 0 && t <= int64_t(n)) {
                            for (uint32_t w = 0; w < words; w++) { out[w] |= in[size_t(t) * words + w]; }
                        }
                    }
                    uint64_t* inI = in.data() + size_t(i) * words;
                    for (uint32_t w = 0; w < words; w++) {
                        uint64_t v = out[w];
                        if (e.def.n) {
                            for (uint32_t s = e.def.at; s < e.def.at + e.def.n && s < frame; s++) {
                                if ((s >> 6) == w) { v &= ~(uint64_t(1) << (s & 63)); }
                            }
                        }
                        for (uint32_t s = e.def2.at; s < e.def2.at + e.def2.n && s < frame; s++) {
                            if ((s >> 6) == w) { v &= ~(uint64_t(1) << (s & 63)); }
                        }
                        for (uint32_t k = 0; k < e.useCount; k++) {
                            for (uint32_t s = e.uses[k].at; s < e.uses[k].at + e.uses[k].n && s < frame; s++) {
                                if ((s >> 6) == w) { v |= uint64_t(1) << (s & 63); }
                            }
                        }
                        if (v != inI[w]) {
                            inI[w] = v;
                            moving = true;
                        }
                    }
                }
            }
        }

        /// 효과·점프 도착·살아 있음을 짓고, 포인터 쓰임을 칸 읽기·쓰기로 바꿈(JO2c). ADDR 포인터(PADD 로 옮긴 것 포함)가 같은 덩이
        /// 안에서 읽기·쓰기·생성·파괴·엔티티 자리로만 쓰이고 덩이를 나가기 전에 죽으면, 그 쓰임이 닿는 칸을 그 자리의 효과에 더함
        /// (memx). 아니면(MOV·부름 인자·메모리에 씀·덩이를 넘음 …) 가리키는 칸을 함수 내내 막음(pinnedAll — addrExtent 칸 수).
        static void analyze(const ScriptModule& m, const ScriptModule::Function& f, uint32_t widest, uint32_t words, Array<OpEffect>* effectsP,
                            Array<uint8_t>* targetP, Array<uint64_t>* liveOutP, Array<uint64_t>* inP, Array<uint64_t>* pinnedAllP,
                            Array<MemX>* memxP) {
            Array<OpEffect>& effects = *effectsP;
            Array<uint8_t>& target = *targetP;
            Array<uint64_t>& pinnedAll = *pinnedAllP;
            Array<MemX>& memx = *memxP;
            const uint32_t n = uint32_t(f.code.size());
            const uint32_t frame = f.frameSlots;
            effects.clear();
            effects.reserve(n);
            target.clear();
            target.resize(size_t(n) + 1);
            for (uint32_t i = 0; i < n; i++) {
                effects.pushBack(effectOf(m, f, f.code[i]));
                if (effects[i].jump) {
                    const int64_t t = int64_t(i) + 1 + jumpRel(f.code[i]);
                    if (t >= 0 && t <= int64_t(n)) { target[size_t(t)] = 1; }
                }
            }
            liveness(f, effects, words, liveOutP, inP);
            const Array<uint64_t>& liveOut = *liveOutP;
            const Array<uint64_t>& in = *inP;
            pinnedAll.clear();
            pinnedAll.resize(words);
            memx.clear();
            memx.resize(n);
            const uint32_t stringSlots = ScriptModuleBuilder::STRING < m.types_.size() ? slotsOf(m.types_[ScriptModuleBuilder::STRING].size) : widest;
            const uint32_t entitySlots = slotsOf(uint32_t(sizeof(Entity)));
            struct Ptr {
                uint32_t slot;
                uint32_t offset;   // 바이트
            };
            struct Rec {
                uint32_t pc;
                uint32_t kind;   // 0 읽기, 1 생성(다 씀), 2 덮음(쓸 수도), 3 읽고 덮음
                uint32_t at;
                uint32_t n;
            };
            for (uint32_t i = 0; i < n; i++) {
                const ScriptOp& addr = f.code[i];
                if (Op(addr.op) != Op::ADDR || addr.b >= frame) { continue; }
                const uint32_t base = addr.b;
                Ptr ptrs[8];
                uint32_t count = 1;
                ptrs[0] = Ptr{ addr.a, 0 };
                Rec recs[32];
                uint32_t recCount = 0;
                bool escape = false;
                for (uint32_t k = i + 1; k < n && count > 0 && !escape; k++) {
                    if (target[k]) {
                        for (uint32_t q = 0; q < count; q++) {
                            if (bitAt(in.data() + size_t(k) * words, ptrs[q].slot)) { escape = true; }
                        }
                        break;
                    }
                    const ScriptOp& o = f.code[k];
                    const OpEffect& e = effects[k];
                    Ptr born[8];
                    uint32_t bornCount = 0;
                    for (uint32_t q = 0; q < count && !escape; q++) {
                        const Ptr p = ptrs[q];
                        bool used = false;
                        for (uint32_t u = 0; u < e.useCount; u++) {
                            if (p.slot >= e.uses[u].at && p.slot < e.uses[u].at + e.uses[u].n) { used = true; }
                        }
                        if (!used) { continue; }
                        // 이 쓰임이 닿는 바이트 [p.offset + off, + bytes) 와 종류(같은 명령에 포인터가 둘이면 둘 다 셈)
                        uint32_t pick[2] = {};
                        uint32_t off[2] = {}, bytes[2] = {};
                        uint32_t picks = 0;
                        const uint32_t typeBytes = o.c < m.types_.size() ? m.types_[o.c].size : 0;
                        const auto add = [&](uint32_t kind, uint32_t o2, uint32_t b2) {
                            if (picks < 2) {
                                pick[picks] = kind;
                                off[picks] = o2;
                                bytes[picks++] = b2;
                            }
                            else { escape = true; }
                        };
                        const Op op = Op(o.op);
                        switch (op) {
                            case Op::LD_I8: case Op::LD_U8: if (o.b == p.slot) { add(0, o.c, 1); } break;
                            case Op::LD_I16: case Op::LD_U16: if (o.b == p.slot) { add(0, o.c, 2); } break;
                            case Op::LD_32: if (o.b == p.slot) { add(0, o.c, 4); } break;
                            case Op::LD_64: if (o.b == p.slot) { add(0, o.c, 8); } break;
                            case Op::LDB: if (o.b == p.slot) { add(0, 0, o.c); } break;
                            case Op::ST_8: case Op::ST_16: case Op::ST_32: case Op::ST_64: {
                                const uint32_t w = op == Op::ST_8 ? 1 : op == Op::ST_16 ? 2 : op == Op::ST_32 ? 4 : 8;
                                if (o.b == p.slot) { escape = true; }   // 포인터 값을 메모리에 씀
                                else { add(2, o.c, w); }
                                break;
                            }
                            case Op::STB:
                                if (p.slot >= o.b && p.slot < uint32_t(o.b) + slotsOf(o.c)) { escape = true; }
                                else { add(2, 0, o.c); }
                                break;
                            case Op::VCONSTRUCT: if (o.a == p.slot) { add(1, 0, typeBytes); } break;
                            case Op::VCOPY: case Op::VMOVE:
                                if (o.a == p.slot) { add(1, 0, typeBytes); }
                                if (o.b == p.slot) { add(op == Op::VMOVE ? 3 : 0, 0, typeBytes); }
                                break;
                            case Op::VCOPY_ASSIGN: case Op::VMOVE_ASSIGN:
                                if (o.a == p.slot) { add(3, 0, typeBytes); }
                                if (o.b == p.slot) { add(op == Op::VMOVE_ASSIGN ? 3 : 0, 0, typeBytes); }
                                break;
                            case Op::VDESTROY: if (o.a == p.slot) { add(3, 0, typeBytes); } break;
                            case Op::STR_K: if (o.a == p.slot) { add(1, 0, stringSlots * 8); } break;
                            case Op::STR_CAT:
                                if (o.a == p.slot) { add(1, 0, stringSlots * 8); }
                                if (o.b == p.slot || o.c == p.slot) { add(0, 0, stringSlots * 8); }
                                break;
                            case Op::STR_EQ: if (o.b == p.slot || o.c == p.slot) { add(0, 0, stringSlots * 8); } break;
                            case Op::STR_LEN: if (o.b == p.slot) { add(0, 0, stringSlots * 8); } break;
                            case Op::PGET: case Op::PHAS: if (o.b == p.slot) { add(0, 0, entitySlots * 8); } break;
                            case Op::PATTACH: case Op::PREMOVE: if (o.a == p.slot) { add(0, 0, entitySlots * 8); } break;
                            case Op::PCHECK: case Op::JT: case Op::JF: break;   // 값만 봄
                            case Op::JLT_I32: case Op::JLE_I32: case Op::JEQ_I32: case Op::JNE_I32: case Op::JLTI_I32: case Op::JLEI_I32:
                            case Op::JGTI_I32: case Op::JGEI_I32: case Op::JEQI_I32: case Op::JNEI_I32: break;
                            case Op::PADD:
                                if (bornCount < 8) { born[bornCount++] = Ptr{ o.a, p.offset + o.c }; }
                                else { escape = true; }
                                break;
                            default: escape = true; break;
                        }
                        if (escape) { break; }
                        if (picks == 0 && op != Op::PADD && op != Op::PCHECK && !isJump(o.op)) { escape = true; }   // 다른 자리 쓰임
                        for (uint32_t c = 0; c < picks && !escape; c++) {
                            if (bytes[c] == 0 || recCount == 32) {
                                escape = true;
                                break;
                            }
                            const uint32_t lo = p.offset + off[c], hi = lo + bytes[c];
                            if (base + (hi + 7) / 8 > frame) {
                                escape = true;
                                break;
                            }
                            if (pick[c] != 1) {
                                recs[recCount++] = Rec{ k, pick[c], base + lo / 8, (hi + 7) / 8 - lo / 8 };
                                continue;
                            }
                            // 생성: 다 덮은 칸만 다 씀, 걸친 앞뒤 칸은 덮음(나머지 바이트가 남음)
                            const uint32_t full0 = (lo + 7) / 8, full1 = hi / 8;
                            if (full1 > full0) {
                                recs[recCount++] = Rec{ k, 1, base + full0, full1 - full0 };
                                if (lo % 8 && recCount < 32) { recs[recCount++] = Rec{ k, 2, base + lo / 8, 1 }; }
                                if (hi % 8 && recCount < 32) { recs[recCount++] = Rec{ k, 2, base + full1, 1 }; }
                                if (recCount == 32) { escape = true; }
                            }
                            else { recs[recCount++] = Rec{ k, 2, base + lo / 8, (hi + 7) / 8 - lo / 8 }; }
                        }
                    }
                    if (escape) { break; }
                    // 포인터 칸을 덮을 수도 있으면 나감(살아 있는 채로 내용 모름), 다 쓰면 그 포인터는 끝
                    uint32_t keep = 0;
                    for (uint32_t q = 0; q < count; q++) {
                        const Ptr p = ptrs[q];
                        const bool hitDef = e.def.n && p.slot >= e.def.at && p.slot < e.def.at + e.def.n;
                        const bool hitClobber = e.clobber.n && p.slot >= e.clobber.at && p.slot < e.clobber.at + e.clobber.n;
                        if (hitClobber && bitAt(liveOut.data() + size_t(k) * words, p.slot)) { escape = true; }
                        if (!hitDef && !hitClobber) { ptrs[keep++] = p; }
                    }
                    count = keep;
                    for (uint32_t q = 0; q < bornCount; q++) {
                        if (count < 8) { ptrs[count++] = born[q]; }
                        else { escape = true; }
                    }
                    if (escape) { break; }
                    if (!e.falls || e.jump) {
                        for (uint32_t q = 0; q < count; q++) {
                            if (bitAt(liveOut.data() + size_t(k) * words, ptrs[q].slot)) { escape = true; }
                        }
                        break;
                    }
                }
                if (escape) {
                    const uint32_t extent = addrExtent(m, f, i, widest);
                    for (uint32_t s = base; s < frame && s < base + extent; s++) { setBit(pinnedAll.data(), s); }
                    continue;
                }
                for (uint32_t r = 0; r < recCount; r++) {
                    MemX& x = memx[recs[r].pc];
                    const OpEffect::Range range{ recs[r].at, recs[r].n };
                    if (recs[r].kind == 0 || recs[r].kind == 3) {
                        if (x.useCount < 2) { x.use[x.useCount++] = range; }
                        else { hullInto(&x.use[1], range); }
                    }
                    if (recs[r].kind == 1) {
                        if (!x.def.n) { x.def = range; }
                        else { hullInto(&x.clobber, range); }
                    }
                    if (recs[r].kind == 2 || recs[r].kind == 3) { hullInto(&x.clobber, range); }
                }
            }
            // 다 쓴 칸이 같은 명령에서 덮이기도 하면(두 포인터) 다 씀은 버림
            for (uint32_t k = 0; k < n; k++) {
                MemX& x = memx[k];
                if (x.def.n && x.clobber.n && x.def.at < x.clobber.at + x.clobber.n && x.clobber.at < x.def.at + x.def.n) {
                    hullInto(&x.clobber, x.def);
                    x.def = OpEffect::Range();
                }
                addMem(&effects[k], x);
            }
            liveness(f, effects, words, liveOutP, inP);
        }
    };


    void ScriptModuleBuilder::optimize(uint32_t func) {
        if (func >= m_.functions_.size()) { return; }
        ScriptModule::Function& f = m_.functions_[func];
        const uint32_t frame = f.frameSlots;
        // 아주 큰 함수는 건너뜀(분석이 칸 × 명령 — 지은 꼴 그대로도 맞음)
        if (frame == 0 || f.code.size() < 2 || f.code.size() > 65536 || frame > 4096) { return; }
        // 루프 빼기가 이름을 바꿀 때 프레임 끝에 새 칸을 붙임(FRESH 까지) — 칸 집합은 그만큼 넉넉히
        const uint32_t FRESH = 32;
        const uint32_t words = (frame + FRESH + 63) / 64;
        // 건드리지 않는 칸(JO2c 부터 pc 구간): 주소가 덩이 밖으로 나간 칸은 함수 내내(analyze 의 pinnedAll — 그 포인터 쓰임으로 잰 칸
        // 수, 모르면 가장 큰 타입), 파괴 표의 칸은 그 구간 [begin − 1, end] 안. 덩이 안에서만 쓴 포인터는 칸 읽기·쓰기로 효과에 들어감.
        uint32_t widest = 2;
        for (const ScriptModule::Type& t : m_.types_) {
            if (slotsOf(t.size) > widest) { widest = slotsOf(t.size); }
        }
        Array<uint64_t> pinnedAll;
        Array<MemX> memx;
        Array<OpEffect> effects;
        Array<uint8_t> target;
        Array<uint64_t> liveOut;
        Array<uint64_t> in;
        // 칸 s 가 pc [lo, hi] 어디선가 막혔는지
        const auto pinnedAt = [&](uint32_t s, uint32_t lo, uint32_t hi) {
            if (s < frame + FRESH && bitAt(pinnedAll.data(), s)) { return true; }
            for (const ScriptModule::Live& l : f.live) {
                const uint32_t ln = l.type < m_.types_.size() ? slotsOf(m_.types_[l.type].size) : frame;
                if (s >= l.slot && s < uint32_t(l.slot) + ln && lo <= l.end && (l.begin == 0 || l.begin - 1 <= hi)) { return true; }
            }
            return false;
        };
        // 판 0: 정리 → 루프 빼기 → 판 1: 다시 정리(새 칸은 frame 밖이라 정리 패스가 손대지 않음 — 보수적)
        for (int phase = 0; phase < 2; phase++) {
            for (int round = 0; round < 4; round++) {
                const uint32_t n = uint32_t(f.code.size());
                // 효과·점프 도착 자리·포인터 쓰임
                ScriptOptimizer::analyze(m_, f, widest, words, &effects, &target, &liveOut, &in, &pinnedAll, &memx);
                bool changed = false;
                for (int pass = 0; pass < 4; pass++) {
                    if (pass > 0) { ScriptOptimizer::liveness(f, effects, words, &liveOut, &in); }
                    bool step = false;
                    if (pass == 0) {
                        // 임시에 계산 → MOV d, t (t 가 거기서 죽음) 를 바로 d 에
                        for (uint32_t i = 0; i + 1 < n; i++) {
                            // 사슬(NOT_B t; MOV u, t; MOV v, u …)은 지운 MOV 자리를 건너 다음 MOV 까지 이어서
                            for (;;) {
                                const OpEffect& e = effects[i];
                                // LDB 는 칸을 먼저 지우고 포인터를 읽어 a 가 b 와 겹치면 안 됨 — 빼 둠(나머지는 피연산자를 다 읽은 뒤 씀)
                                if (e.def.n == 0 || e.clobber.n != 0 || Op(f.code[i].op) == Op::NOP || Op(f.code[i].op) == Op::LDB) { break; }
                                uint32_t j = i + 1;
                                while (j < n && !target[j] && Op(f.code[j].op) == Op::NOP) { j++; }
                                if (j >= n || target[j]) { break; }
                                ScriptOp& mv = f.code[j];
                                const bool isMov = Op(mv.op) == Op::MOV || Op(mv.op) == Op::MOVN;
                                if (!isMov) { break; }
                                const uint32_t w = Op(mv.op) == Op::MOV ? 1 : mv.c;
                                if (mv.b != e.def.at || w != e.def.n || mv.a == mv.b) { break; }
                                const uint32_t t = e.def.at, d = mv.a;
                                if (d + w > frame || t + w > frame || (d < t + w && t < d + w)) { break; }
                                bool ok = true;
                                for (uint32_t s = 0; ok && s < w; s++) {
                                    ok = !pinnedAt(t + s, i, j) && !pinnedAt(d + s, i, j) && !bitAt(liveOut.data() + size_t(j) * words, t + s);
                                }
                                if (!ok) { break; }
                                f.code[i].a = uint16_t(d);
                                mv = ScriptOp();
                                effects[i] = ScriptOptimizer::effectOf(m_, f, f.code[i]);
                                addMem(&effects[i], memx[i]);
                                effects[j] = OpEffect();
                                effects[j].pure = true;
                                step = true;
                            }
                        }
                    }
                    else if (pass == 1) {
                        // 복사 전파: MOV a, b 뒤 같은 덩이 안에서 a 읽기를 b 로(a·b 가 다시 쓰일 때까지)
                        for (uint32_t i = 0; i < n; i++) {
                            const ScriptOp mv = f.code[i];
                            if (Op(mv.op) != Op::MOV || mv.a == mv.b || mv.a >= frame || mv.b >= frame) { continue; }
                            if (pinnedAt(mv.a, i, i) || pinnedAt(mv.b, i, i)) { continue; }
                            for (uint32_t j = i + 1; j < n && !target[j]; j++) {
                                if (pinnedAt(mv.a, j, j) || pinnedAt(mv.b, j, j)) { break; }
                                OpEffect& e = effects[j];
                                bool blocked = false;
                                for (uint32_t k = 0; k < e.useCount; k++) {
                                    const OpEffect::Range& r = e.uses[k];
                                    if (r.n != 1 && mv.a >= r.at && mv.a < r.at + r.n) { blocked = true; }
                                }
                                if (blocked) { break; }
                                ScriptOp& o = f.code[j];
                                bool swapped = false;
                                if ((e.singles & 1) && o.a == mv.a) {
                                    o.a = mv.b;
                                    swapped = true;
                                }
                                if ((e.singles & 2) && o.b == mv.a) {
                                    o.b = mv.b;
                                    swapped = true;
                                }
                                if ((e.singles & 4) && o.c == mv.a) {
                                    o.c = mv.b;
                                    swapped = true;
                                }
                                if (swapped) {
                                    e = ScriptOptimizer::effectOf(m_, f, o);
                                    addMem(&e, memx[j]);
                                    step = true;
                                }
                                const auto hits = [&](const OpEffect::Range& r) {
                                    return r.n && ((mv.a >= r.at && mv.a < r.at + r.n) || (mv.b >= r.at && mv.b < r.at + r.n));
                                };
                                if (hits(e.def) || hits(e.def2) || hits(e.clobber) || !e.falls || e.jump) { break; }
                            }
                        }
                    }
                    else if (pass == 2) {
                        // 죽은 쓰기(칸만 쓰는 명령의 결과를 아무도 안 읽음)·제자리 MOV
                        for (uint32_t i = 0; i < n; i++) {
                            const OpEffect& e = effects[i];
                            ScriptOp& o = f.code[i];
                            if (!e.pure || Op(o.op) == Op::NOP) { continue; }
                            bool dead = Op(o.op) == Op::MOV && o.a == o.b;
                            if (!dead && e.def.n && e.def.at + e.def.n <= frame) {
                                dead = true;
                                for (uint32_t s = e.def.at; dead && s < e.def.at + e.def.n; s++) {
                                    dead = !pinnedAt(s, i, i) && !bitAt(liveOut.data() + size_t(i) * words, s);
                                }
                            }
                            if (!dead) { continue; }
                            o = ScriptOp();
                            effects[i] = OpEffect();
                            effects[i].pure = true;
                            step = true;
                        }
                    }
                    else {
                        // 합친 명령(spec-57 JO3): [LOADI k] + 비교 + JT/JF → J*_I32 / J*I_I32, LOADI k + ADD/SUB → ADDI_I32.
                        // 합친 명령은 마지막 명령(점프·덧셈) 자리에 앉고 앞 것은 빈 명령 — 사이에 빈 명령만 있고 도착 자리가 없을 때,
                        // 중간 칸(비교 결과·k)이 그 뒤 죽고 막히지 않았을 때, 즉치·거리가 16비트에 들 때.
                        const auto prevOf = [&](uint32_t at, uint32_t* out) {
                            // at 앞의 빈 명령이 아닌 명령(사이 자리·at 에 도착 없음)
                            if (target[at]) { return false; }
                            for (uint32_t q = at; q-- > 0;) {
                                if (Op(f.code[q].op) != Op::NOP) {
                                    *out = q;
                                    return true;
                                }
                                if (target[q]) { return false; }
                            }
                            return false;
                        };
                        const auto fits16 = [](int64_t v) { return v >= -32768 && v <= 32767; };
                        for (uint32_t j = 0; j < n; j++) {
                            ScriptOp& jo = f.code[j];
                            const Op jop = Op(jo.op);
                            if (jop == Op::JT || jop == Op::JF) {
                                uint32_t ci = 0;
                                if (!prevOf(j, &ci)) { continue; }
                                const ScriptOp cm = f.code[ci];
                                const Op cop = Op(cm.op);
                                if (cop != Op::LT_I32 && cop != Op::LE_I32 && cop != Op::EQ_I32 && cop != Op::NE_I32) { continue; }
                                if (cm.a != jo.a || cm.a >= frame || pinnedAt(cm.a, ci, j) || bitAt(liveOut.data() + size_t(j) * words, cm.a)) { continue; }
                                const int64_t rel = jumpRel(jo);
                                if (!fits16(rel)) { continue; }
                                const bool onTrue = jop == Op::JT;
                                // 즉치 꼴: 바로 앞 LOADI k 가 피연산자 하나이고 비교 뒤 죽음
                                uint32_t qi = 0;
                                bool imm = false;
                                int32_t kv = 0;
                                bool kRight = false;
                                if (cm.b != cm.c && prevOf(ci, &qi) && Op(f.code[qi].op) == Op::LOADI) {
                                    const ScriptOp q = f.code[qi];
                                    kv = int32_t(uint32_t(q.b) | (uint32_t(q.c) << 16));
                                    if ((q.a == cm.b || q.a == cm.c) && q.a < frame && fits16(kv) && !pinnedAt(q.a, qi, j) &&
                                        !bitAt(liveOut.data() + size_t(ci) * words, q.a)) {
                                        imm = true;
                                        kRight = q.a == cm.c;
                                    }
                                }
                                ScriptOp nj;
                                if (imm) {
                                    // r ? k (kRight) 또는 k ? r
                                    Op op = Op::NOP;
                                    if (cop == Op::LT_I32) { op = kRight ? (onTrue ? Op::JLTI_I32 : Op::JGEI_I32) : (onTrue ? Op::JGTI_I32 : Op::JLEI_I32); }
                                    else if (cop == Op::LE_I32) { op = kRight ? (onTrue ? Op::JLEI_I32 : Op::JGTI_I32) : (onTrue ? Op::JGEI_I32 : Op::JLTI_I32); }
                                    else if (cop == Op::EQ_I32) { op = onTrue ? Op::JEQI_I32 : Op::JNEI_I32; }
                                    else { op = onTrue ? Op::JNEI_I32 : Op::JEQI_I32; }
                                    nj.op = uint16_t(op);
                                    nj.a = kRight ? cm.b : cm.c;
                                    nj.b = uint16_t(int16_t(kv));
                                }
                                else {
                                    // !(x < y) == y <= x, !(x <= y) == y < x (정수라 뒤집어도 같음)
                                    Op op = Op::NOP;
                                    uint16_t x = cm.b, y = cm.c;
                                    if (cop == Op::LT_I32) {
                                        op = onTrue ? Op::JLT_I32 : Op::JLE_I32;
                                        if (!onTrue) { x = cm.c; y = cm.b; }
                                    }
                                    else if (cop == Op::LE_I32) {
                                        op = onTrue ? Op::JLE_I32 : Op::JLT_I32;
                                        if (!onTrue) { x = cm.c; y = cm.b; }
                                    }
                                    else if (cop == Op::EQ_I32) { op = onTrue ? Op::JEQ_I32 : Op::JNE_I32; }
                                    else { op = onTrue ? Op::JNE_I32 : Op::JEQ_I32; }
                                    nj.op = uint16_t(op);
                                    nj.a = x;
                                    nj.b = y;
                                }
                                nj.c = uint16_t(int16_t(rel));
                                jo = nj;
                                effects[j] = ScriptOptimizer::effectOf(m_, f, jo);
                                f.code[ci] = ScriptOp();
                                effects[ci] = OpEffect();
                                effects[ci].pure = true;
                                if (imm) {
                                    f.code[qi] = ScriptOp();
                                    effects[qi] = OpEffect();
                                    effects[qi].pure = true;
                                }
                                step = true;
                            }
                            else if (jop == Op::ADD_I32 || jop == Op::SUB_I32) {
                                uint32_t qi = 0;
                                if (!prevOf(j, &qi) || Op(f.code[qi].op) != Op::LOADI) { continue; }
                                const ScriptOp q = f.code[qi];
                                const uint16_t k = q.a;
                                if (jo.b == jo.c || k >= frame || pinnedAt(k, qi, j)) { continue; }
                                if (jop == Op::SUB_I32 && jo.c != k) { continue; }
                                if (jop == Op::ADD_I32 && jo.b != k && jo.c != k) { continue; }
                                int64_t v = int32_t(uint32_t(q.b) | (uint32_t(q.c) << 16));
                                if (jop == Op::SUB_I32) { v = -v; }
                                if (!fits16(v)) { continue; }
                                // k 가 뒤에서 읽히면 안 됨(덧셈이 k 를 다시 쓰면 그 값은 새 값)
                                if (jo.a != k && bitAt(liveOut.data() + size_t(j) * words, k)) { continue; }
                                ScriptOp na;
                                na.op = uint16_t(Op::ADDI_I32);
                                na.a = jo.a;
                                na.b = jo.b == k ? jo.c : jo.b;
                                na.c = uint16_t(int16_t(v));
                                jo = na;
                                effects[j] = ScriptOptimizer::effectOf(m_, f, jo);
                                f.code[qi] = ScriptOp();
                                effects[qi] = OpEffect();
                                effects[qi].pure = true;
                                step = true;
                            }
                        }
                    }
                    changed = changed || step;
                }
                if (!changed) { break; }
                // 빈 명령 빼기: 새 자리 표(옛 pc → 그 자리나 뒤의 첫 남은 명령) — 점프·줄 표·파괴 표를 다시 매김
                Array<uint32_t> map;
                map.resize(size_t(n) + 1);
                uint32_t kept = 0;
                for (uint32_t i = 0; i < n; i++) {
                    map[i] = kept;
                    if (Op(f.code[i].op) != Op::NOP) { kept++; }
                }
                map[n] = kept;
                Array<ScriptOp> code;
                code.reserve(kept);
                for (uint32_t i = 0; i < n; i++) {
                    ScriptOp o = f.code[i];
                    if (Op(o.op) == Op::NOP) { continue; }
                    if (isJump(o.op)) {
                        const int64_t t = int64_t(i) + 1 + jumpRel(o);
                        // 빈 명령만 빠지므로 거리는 줄기만 함 — 짧은 점프에도 듦
                        if (t >= 0 && t <= int64_t(n)) { setJumpRel(&o, int64_t(map[size_t(t)]) - int64_t(map[i] + 1)); }
                    }
                    code.pushBack(o);
                }
                f.code = static_cast<Array<ScriptOp>&&>(code);
                Array<ScriptModule::Line> lines;
                for (const ScriptModule::Line& l : f.lines) {
                    ScriptModule::Line nl;
                    nl.pc = l.pc <= n ? map[l.pc] : kept;
                    nl.line = l.line;
                    if (nl.pc >= kept) { continue; }
                    // 같은 자리로 모이면 뒤 것(그 자리 명령의 줄)이 이김
                    if (lines.size() && lines.back().pc == nl.pc) { lines.back() = nl; }
                    else if (!lines.size() || lines.back().line != nl.line) { lines.pushBack(nl); }
                }
                f.lines = static_cast<Array<ScriptModule::Line>&&>(lines);
                for (ScriptModule::Live& l : f.live) {
                    l.begin = l.begin <= n ? map[l.begin] : kept;
                    l.end = l.end <= n ? map[l.end] : kept;
                }
            }
            if (phase == 1) { break; }
            // 루프 불변 빼기(spec-57 JO2b): 뒤로 가는 점프 j → t 의 몸 [t, j] 에 메모리 쓰기·부름이 없으면, 몸에서 안 바뀌는 칸만 읽는
            // 순수 명령과 파라미터 포인터(함수에서 다시 안 씀) 읽기를 t 앞으로 옮김. 몸 안에서 t 로 오는 점프는 옮긴 명령 뒤로, 밖에서
            // 오는 길은 옮긴 명령부터. 쓰는 칸을 몸 안에서 또 쓰거나 t 에서 살아 있으면, 그 값이 덩이 안에서 끝날 때 새 칸으로 이름을 바꿈.
            // 쓰기는 늘 제자리 — 중단 때 메모리는 그대로, 단계(뒤로 가는 점프·부름)·float 순서도 그대로.
            bool hoisted = false;
            for (uint32_t moves = 0; moves < 64 && f.code.size() <= 4096; moves++) {
                const uint32_t n = uint32_t(f.code.size());
                ScriptOptimizer::analyze(m_, f, widest, words, &effects, &target, &liveOut, &in, &pinnedAll, &memx);
                // 함수 안에서 한 번도 안 쓰는 파라미터 칸(주소가 나가지 않고 포인터로도 안 씀) — 그 포인터 읽기는 어디서 해도 같은 곳을 읽음
                Array<uint64_t> stable;
                stable.resize(words);
                for (uint32_t s = 0; s < f.paramSlots && s < frame; s++) {
                    if (!pinnedAt(s, 0, n)) { setBit(stable.data(), s); }
                }
                for (uint32_t i = 0; i < n; i++) {
                    const OpEffect& e = effects[i];
                    for (uint32_t s = e.def.at; s < e.def.at + e.def.n && s < f.paramSlots; s++) { clearBit(stable.data(), s); }
                    for (uint32_t s = e.def2.at; s < e.def2.at + e.def2.n && s < f.paramSlots; s++) { clearBit(stable.data(), s); }
                    for (uint32_t s = e.clobber.at; s < e.clobber.at + e.clobber.n && s < f.paramSlots; s++) { clearBit(stable.data(), s); }
                }
                const auto overlaps = [](const OpEffect::Range& a, const OpEffect::Range& b) {
                    return a.n && b.n && a.at < b.at + b.n && b.at < a.at + a.n;
                };
                bool moved = false;
                for (uint32_t j = 0; j < n && !moved; j++) {
                    if (!effects[j].jump) { continue; }
                    const int64_t tt = int64_t(j) + 1 + jumpRel(f.code[j]);
                    if (tt < 0 || tt > int64_t(j)) { continue; }
                    const uint32_t t = uint32_t(tt);
                    // 몸: 읽기·점프·순수만, 밖에서 몸 가운데로 들어오는 점프 없음
                    bool clean = true;
                    for (uint32_t k = t; clean && k <= j; k++) {
                        switch (Op(f.code[k].op)) {
                            case Op::LD_I8: case Op::LD_U8: case Op::LD_I16: case Op::LD_U16: case Op::LD_32: case Op::LD_64: case Op::LDB:
                            case Op::NFIELD: case Op::PGET: case Op::PHAS: case Op::STR_LEN: case Op::STR_EQ: case Op::PCHECK:
                            case Op::JMP: case Op::JT: case Op::JF: case Op::RET:
                            case Op::JLT_I32: case Op::JLE_I32: case Op::JEQ_I32: case Op::JNE_I32: case Op::JLTI_I32: case Op::JLEI_I32:
                            case Op::JGTI_I32: case Op::JGEI_I32: case Op::JEQI_I32: case Op::JNEI_I32:
                                break;
                            default: clean = effects[k].pure; break;
                        }
                    }
                    for (uint32_t k = 0; clean && k < n; k++) {
                        if (!effects[k].jump || (k >= t && k <= j)) { continue; }
                        const int64_t tk = int64_t(k) + 1 + jumpRel(f.code[k]);
                        if (tk > int64_t(t) && tk <= int64_t(j)) { clean = false; }
                    }
                    if (!clean) { continue; }
                    for (uint32_t i = t; i < j && !moved; i++) {
                        const ScriptOp o = f.code[i];
                        const OpEffect& e = effects[i];
                        const Op op = Op(o.op);
                        if (op == Op::NOP || op == Op::ADDR || e.def.n == 0 || e.def.at + e.def.n > f.frameSlots) { continue; }
                        const bool load = (op == Op::LD_I8 || op == Op::LD_U8 || op == Op::LD_I16 || op == Op::LD_U16 || op == Op::LD_32 ||
                                           op == Op::LD_64) && o.b < f.paramSlots && bitAt(stable.data(), o.b);
                        if (!e.pure && !load) { continue; }
                        bool ok = true;
                        for (uint32_t s = e.def.at; ok && s < e.def.at + e.def.n; s++) { ok = !pinnedAt(s, t, j); }
                        // 읽는 칸이 몸에서 안 바뀜
                        for (uint32_t u = 0; ok && u < e.useCount; u++) {
                            for (uint32_t k = t; ok && k <= j; k++) {
                                ok = !overlaps(effects[k].def, e.uses[u]) && !overlaps(effects[k].def2, e.uses[u]) && !overlaps(effects[k].clobber, e.uses[u]);
                            }
                        }
                        // 옮기면 늘어나는 짧은 점프 거리가 16비트에 드는지
                        for (uint32_t k = 0; ok && k < n; k++) {
                            if (!isShortJump(f.code[k].op)) { continue; }
                            const int64_t tk = int64_t(k) + 1 + jumpRel(f.code[k]);
                            const bool inside = k >= t && k <= j;
                            const int64_t nt = tk == int64_t(t) ? (inside ? t + 1 : t) : (tk > int64_t(t) && tk <= int64_t(i) ? tk + 1 : tk);
                            const int64_t nk = k >= t && k < i ? k + 1 : k;
                            ok = nt - (nk + 1) >= -32768 && nt - (nk + 1) <= 32767;
                        }
                        if (!ok) { continue; }
                        // 쓰는 칸: 몸에서 i 만 쓰고 t 에서 살아 있지 않으면 그대로
                        bool direct = true;
                        for (uint32_t s = e.def.at; direct && s < e.def.at + e.def.n; s++) { direct = !bitAt(in.data() + size_t(t) * words, s); }
                        for (uint32_t k = t; direct && k <= j; k++) {
                            direct = k == i || (!overlaps(effects[k].def, e.def) && !overlaps(effects[k].def2, e.def) && !overlaps(effects[k].clobber, e.def));
                        }
                        if (!direct) {
                            // 이름 바꾸기: 칸 하나 값이 i 뒤 같은 덩이 안에서 끝나야 함(읽는 자리를 모아 새 칸으로)
                            if (e.def.n != 1 || f.frameSlots >= frame + FRESH || f.frameSlots >= 0xFFFF) { continue; }
                            const uint32_t d = e.def.at;
                            uint32_t at[16];
                            uint8_t fields[16];
                            uint32_t count = 0;
                            bool ends = false;
                            for (uint32_t k = i + 1; k <= j; k++) {
                                if (target[k]) { break; }
                                const OpEffect& ek = effects[k];
                                const ScriptOp& ok2 = f.code[k];
                                bool covered = false, other = false;
                                for (uint32_t u = 0; u < ek.useCount; u++) {
                                    const OpEffect::Range& r = ek.uses[u];
                                    if (d >= r.at && d < r.at + r.n) {
                                        covered = true;
                                        if (r.n != 1) { other = true; }
                                    }
                                }
                                uint8_t mask = 0;
                                if ((ek.singles & 1) && ok2.a == d) { mask |= 1; }
                                if ((ek.singles & 2) && ok2.b == d) { mask |= 2; }
                                if ((ek.singles & 4) && ok2.c == d) { mask |= 4; }
                                if (other || (covered && mask == 0) || (mask && count == 16)) { break; }
                                if (mask) {
                                    at[count] = k;
                                    fields[count++] = mask;
                                }
                                const OpEffect::Range one{ d, 1 };
                                if (overlaps(ek.def, one) || overlaps(ek.def2, one) || overlaps(ek.clobber, one) || !bitAt(liveOut.data() + size_t(k) * words, d)) {
                                    ends = true;
                                    break;
                                }
                                if (ek.jump || !ek.falls) { break; }
                            }
                            if (!ends) { continue; }
                            const uint16_t fresh = uint16_t(f.frameSlots++);
                            f.code[i].a = fresh;
                            for (uint32_t c = 0; c < count; c++) {
                                ScriptOp& u = f.code[at[c]];
                                if (fields[c] & 1) { u.a = fresh; }
                                if (fields[c] & 2) { u.b = fresh; }
                                if (fields[c] & 4) { u.c = fresh; }
                            }
                        }
                        // i 를 t 로: [t, i) 는 한 칸 뒤로. 점프는 옛 자리로 셈 — t 로 가는 몸 안 점프는 t + 1, 밖은 t, (t, i] 는 + 1
                        for (uint32_t k = 0; k < n; k++) {
                            if (!isJump(f.code[k].op)) { continue; }
                            const int64_t tk = int64_t(k) + 1 + jumpRel(f.code[k]);
                            if (tk < 0 || tk > int64_t(n)) { continue; }
                            const bool inside = k >= t && k <= j;
                            const int64_t nt = tk == int64_t(t) ? (inside ? t + 1 : t) : (tk > int64_t(t) && tk <= int64_t(i) ? tk + 1 : tk);
                            const int64_t nk = k >= t && k < i ? k + 1 : k;
                            setJumpRel(&f.code[k], nt - (nk + 1));   // 들어가는지는 앞에서 봄
                        }
                        // 줄: pc 마다 줄로 펴서 같이 옮기고(옮긴 명령은 t 의 줄) 다시 묶음
                        Array<uint32_t> lineAt;
                        lineAt.resize(n);
                        uint32_t li = 0, line = 0;
                        for (uint32_t pc = 0; pc < n; pc++) {
                            while (li < f.lines.size() && f.lines[li].pc <= pc) { line = f.lines[li++].line; }
                            lineAt[pc] = line;
                        }
                        const ScriptOp movedOp = f.code[i];
                        for (uint32_t k = i; k > t; k--) {
                            f.code[k] = f.code[k - 1];
                            lineAt[k] = lineAt[k - 1];
                        }
                        f.code[t] = movedOp;
                        f.lines.clear();
                        uint32_t prev = 0;
                        for (uint32_t pc = 0; pc < n; pc++) {
                            if (lineAt[pc] == prev) { continue; }
                            ScriptModule::Line nl;
                            nl.pc = pc;
                            nl.line = lineAt[pc];
                            f.lines.pushBack(nl);
                            prev = lineAt[pc];
                        }
                        for (ScriptModule::Live& l : f.live) {
                            if (l.begin > t && l.begin <= i) { l.begin++; }
                            if (l.end > t && l.end <= i) { l.end++; }
                        }
                        moved = true;
                        hoisted = true;
                    }
                }
                if (!moved) { break; }
            }
            if (!hoisted) { break; }
        }
    }

    bool ScriptModuleBuilder::finish(ScriptModule* out, String* error) {
        String why;
        if (failed_) { why = failReason_.clone(); }
        const uint32_t typeCount = uint32_t(m_.types_.size());
        const uint32_t funcCount = uint32_t(m_.functions_.size());
        for (uint32_t fi = 0; why.empty() && fi < funcCount; fi++) {
            const ScriptModule::Function& f = m_.functions_[fi];
            const uint32_t frame = f.frameSlots;
            const uint32_t size = uint32_t(f.code.size());
            uint32_t retSlots = 0;
            if (f.file >= m_.files_.size() && m_.files_.size() > 0) {
                why = "bad file";
            }
            if (f.retType != VOID) {
                if (f.retType >= typeCount) { why = "bad return type"; }
                else { retSlots = slotsOf(m_.types_[f.retType].size); }
            }
            if (why.empty() && (f.paramSlots > frame || retSlots > frame)) { why = "frame smaller than params or return"; }
            if (why.empty() && (size == 0 || (f.code.back().op != uint16_t(Op::RET) && f.code.back().op != uint16_t(Op::JMP)))) {
                why = "function does not end with RET or JMP";
            }
            for (uint32_t pc = 0; why.empty() && pc < size; pc++) {
                const ScriptOp& o = f.code[pc];
                const uint32_t imm = uint32_t(o.b) | (uint32_t(o.c) << 16);
                const int64_t target = int64_t(pc) + 1 + int64_t(int32_t(imm));
                // 칸 s 부터 w 칸이 프레임 안인가.
                auto in = [frame](uint32_t s, uint32_t w) { return s + w <= frame; };
                bool ok = true;
                switch (Op(o.op)) {
                    case Op::NOP: break;
                    case Op::MOV: ok = in(o.a, 1) && in(o.b, 1); break;
                    case Op::MOVN: ok = in(o.a, o.c) && in(o.b, o.c); break;
                    case Op::LOADI: ok = in(o.a, 1); break;
                    case Op::LOADK: ok = in(o.a, 1) && imm < m_.constants_.size(); break;
                    case Op::LOADKN: ok = in(o.a, o.c) && uint32_t(o.b) + o.c <= m_.constants_.size(); break;

                    case Op::ADD_I32: case Op::SUB_I32: case Op::MUL_I32: case Op::DIV_I32: case Op::MOD_I32: case Op::DIV_U32: case Op::MOD_U32:
                    case Op::AND_I32: case Op::OR_I32: case Op::XOR_I32: case Op::SHL_I32: case Op::SHR_I32: case Op::SHR_U32:
                    case Op::EQ_I32: case Op::NE_I32: case Op::LT_I32: case Op::LE_I32: case Op::LT_U32: case Op::LE_U32:
                    case Op::ADD_I64: case Op::SUB_I64: case Op::MUL_I64: case Op::DIV_I64: case Op::MOD_I64: case Op::DIV_U64: case Op::MOD_U64:
                    case Op::AND_I64: case Op::OR_I64: case Op::XOR_I64: case Op::SHL_I64: case Op::SHR_I64: case Op::SHR_U64:
                    case Op::EQ_I64: case Op::NE_I64: case Op::LT_I64: case Op::LE_I64: case Op::LT_U64: case Op::LE_U64:
                    case Op::ADD_F32: case Op::SUB_F32: case Op::MUL_F32: case Op::DIV_F32:
                    case Op::EQ_F32: case Op::NE_F32: case Op::LT_F32: case Op::LE_F32:
                    case Op::ADD_V2: case Op::SUB_V2: case Op::MUL_V2: case Op::DIV_V2: case Op::SCALE_V2: case Op::DIVS_V2:
                        ok = in(o.a, 1) && in(o.b, 1) && in(o.c, 1);
                        break;
                    case Op::NEG_I32: case Op::NOT_I32: case Op::NEG_I64: case Op::NOT_I64: case Op::NEG_F32: case Op::NEG_V2: case Op::NOT_B:
                    case Op::I32_F32: case Op::U32_F32: case Op::I64_F32: case Op::U64_F32: case Op::F32_I32: case Op::F32_U32: case Op::F32_I64:
                    case Op::F32_U64: case Op::I32_I64: case Op::U32_U64: case Op::I64_I32: case Op::SEXT8: case Op::ZEXT8: case Op::SEXT16:
                    case Op::ZEXT16: case Op::PADD:
                    case Op::LD_I8: case Op::LD_U8: case Op::LD_I16: case Op::LD_U16: case Op::LD_32: case Op::LD_64:
                    case Op::ST_8: case Op::ST_16: case Op::ST_32: case Op::ST_64:
                        ok = in(o.a, 1) && in(o.b, 1);
                        break;
                    case Op::ADD_V3: case Op::SUB_V3: case Op::MUL_V3: case Op::DIV_V3:
                    case Op::ADD_V4: case Op::SUB_V4: case Op::MUL_V4: case Op::DIV_V4:
                        ok = in(o.a, 2) && in(o.b, 2) && in(o.c, 2);
                        break;
                    case Op::QMUL: case Op::QROT:
                        ok = in(o.a, 2) && in(o.b, 2) && in(o.c, 2);
                        break;
                    case Op::NEG_V3: case Op::NEG_V4: ok = in(o.a, 2) && in(o.b, 2); break;
                    case Op::SCALE_V3: case Op::SCALE_V4: case Op::DIVS_V3: case Op::DIVS_V4: ok = in(o.a, 2) && in(o.b, 2) && in(o.c, 1); break;
                    case Op::ADDR: ok = in(o.a, 1) && o.b < frame; break;
                    case Op::LDB: ok = o.c > 0 && in(o.a, slotsOf(o.c)) && in(o.b, 1); break;
                    case Op::STB: ok = o.c > 0 && in(o.a, 1) && in(o.b, slotsOf(o.c)); break;
                    case Op::VCONSTRUCT: case Op::VDESTROY: ok = in(o.a, 1) && o.c < typeCount; break;
                    case Op::VCOPY: case Op::VMOVE: case Op::VCOPY_ASSIGN: case Op::VMOVE_ASSIGN:
                        ok = in(o.a, 1) && in(o.b, 1) && o.c < typeCount;
                        break;
                    case Op::STR_K: ok = in(o.a, 1) && imm < m_.strings_.size(); break;
                    case Op::STR_CAT: case Op::STR_EQ: ok = in(o.a, 1) && in(o.b, 1) && in(o.c, 1); break;
                    case Op::STR_LEN: ok = in(o.a, 1) && in(o.b, 1); break;
                    case Op::JMP: ok = target >= 0 && target < int64_t(size); break;
                    case Op::JT: case Op::JF: ok = in(o.a, 1) && target >= 0 && target < int64_t(size); break;
                    case Op::JLT_I32: case Op::JLE_I32: case Op::JEQ_I32: case Op::JNE_I32: {
                        const int64_t t2 = int64_t(pc) + 1 + int16_t(o.c);
                        ok = in(o.a, 1) && in(o.b, 1) && t2 >= 0 && t2 < int64_t(size);
                        break;
                    }
                    case Op::JLTI_I32: case Op::JLEI_I32: case Op::JGTI_I32: case Op::JGEI_I32: case Op::JEQI_I32: case Op::JNEI_I32: {
                        const int64_t t2 = int64_t(pc) + 1 + int16_t(o.c);
                        ok = in(o.a, 1) && t2 >= 0 && t2 < int64_t(size);
                        break;
                    }
                    case Op::ADDI_I32: ok = in(o.a, 1) && in(o.b, 1); break;
                    case Op::CALL: {
                        if (o.b >= funcCount) {
                            ok = false;
                            break;
                        }
                        const ScriptModule::Function& callee = m_.functions_[o.b];
                        const uint32_t calleeRet = callee.retType == VOID || callee.retType >= typeCount ? 0 : slotsOf(m_.types_[callee.retType].size);
                        ok = in(o.a, callee.paramSlots) && in(o.a, calleeRet) && o.a < frame;
                        break;
                    }
                    case Op::RET:
                        // 반환값은 칸 0 으로 옮겨지므로 겹치면 안 됨(a == 0 이면 그 자리 그대로).
                        ok = f.retType == VOID || (in(o.a, retSlots) && (o.a == 0 || o.a >= retSlots));
                        break;
                    case Op::NCALL: {
                        if (o.b >= m_.natives_.size()) {
                            ok = false;
                            break;
                        }
                        const ScriptModule::Native& n = m_.natives_[o.b];
                        const uint32_t nret = n.retPointer ? 1 : n.retType == VOID || n.retType >= typeCount ? 0 : slotsOf(m_.types_[n.retType].size);
                        ok = (o.a & 1) == 0 && in(o.a, n.argSlots) && in(o.a, nret) && (n.retPointer || n.retType == VOID || n.retType < typeCount);
                        for (const ScriptField& c : n.costlyArgs) {
                            ok = ok && c.type < typeCount && m_.types_[c.type].costly && c.offset + slotsOf(m_.types_[c.type].size) <= n.argSlots;
                        }
                        break;
                    }
                    case Op::NFIELD: ok = in(o.a, 1) && in(o.b, 1) && o.c < m_.fieldRefs_.size(); break;
                    case Op::PCHECK: ok = in(o.a, 1); break;
                    case Op::PGET: case Op::PHAS: ok = in(o.a, 1) && in(o.b, 1) && o.c < m_.parts_.size(); break;
                    case Op::PATTACH: case Op::PREMOVE: ok = in(o.a, 1) && o.c < m_.parts_.size(); break;

                    default: ok = false; break;
                }
                if (!ok) {
                    char num[16];
                    std::snprintf(num, sizeof(num), "%u", pc);
                    why = String("bad operands in ") + f.name.view() + " at pc " + num;
                }
            }
            for (const ScriptModule::Live& l : f.live) {
                if (!why.empty()) { break; }
                if (l.type >= typeCount || !m_.types_[l.type].costly || l.begin > l.end || l.end > size ||
                    uint32_t(l.slot) + slotsOf(m_.types_[l.type].size) > frame) {
                    why = String("bad live entry in ") + f.name.view();
                }
            }
        }
        // 해석 부품 기술: 타입·칸 범위·훅 꼴(인자 칸 수·void)
        for (uint32_t pi = 0; why.empty() && pi < m_.partInfos_.size(); pi++) {
            const ScriptPartInfo& p = m_.partInfos_[pi];
            const auto hook = [&](uint32_t fn, uint16_t params, bool need) {
                if (fn == ~0u) { return !need; }
                return fn < funcCount && m_.functions_[fn].paramSlots == params && m_.functions_[fn].retType == VOID;
            };
            bool ok = p.type < typeCount && m_.types_[p.type].struct_ && m_.types_[p.type].size == p.size && m_.types_[p.type].align == p.align &&
                      hook(p.init, 1, true) && hook(p.update, 3, false) && hook(p.onReady, 2, false) && hook(p.onDestroy, 2, false) && hook(p.onReload, 2, false);
            for (uint32_t k = 0; ok && k < p.fields.size(); k++) {
                const ScriptPartField& f = p.fields[k];
                ok = f.type < typeCount && uint64_t(f.offset) + m_.types_[f.type].size <= p.size && f.enumNames.size() == f.enumValues.size();
                if (!ok) { break; }
                switch (f.kind) {
                    case ScriptPartField::Kind::VALUE:
                        ok = f.type == BOOL || f.type == I32 || f.type == U32 || f.type == F32 || (f.type >= VEC2 && f.type <= STRING);
                        break;
                    case ScriptPartField::Kind::ENUM: ok = f.type >= I8 && f.type <= U64; break;
                    case ScriptPartField::Kind::ENTITY: ok = !m_.types_[f.type].apiModule.empty(); break;
                    default: ok = false; break;
                }
            }
            if (!ok) { why = String("bad part info ") + p.name.view(); }
        }
        if (!why.empty()) {
            if (error) { *error = static_cast<String&&>(why); }
            failed_ = false;
            failReason_ = String();
            ScriptModuleBuilder fresh;
            m_ = static_cast<ScriptModule&&>(fresh.m_);
            return false;
        }
        m_.valid_ = true;
        *out = static_cast<ScriptModule&&>(m_);
        ScriptModuleBuilder fresh;
        m_ = static_cast<ScriptModule&&>(fresh.m_);
        return true;
    }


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

    ScriptStatus ScriptVm::run(const ScriptModule& m, const ScriptLimits& limits, ScriptBudget* budget) {
        const ScriptValues values(m);
        const TimePoint start = limits.timeNs > 0 ? TimePoint::now() : TimePoint();
        Frame* fr = &frames_.back();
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
            break; \
        }
#define YR_VEC(N, EXPR) \
        { \
            float x[4], y[4], r[4]; \
            rdVec(fp, ins.b, x, N); \
            rdVec(fp, ins.c, y, N); \
            for (uint32_t i = 0; i < N; i++) { r[i] = EXPR; } \
            wrVec(fp, ins.a, r, N); \
            break; \
        }
#define YR_VNEG(N) \
        { \
            float x[4]; \
            rdVec(fp, ins.b, x, N); \
            for (uint32_t i = 0; i < N; i++) { x[i] = -x[i]; } \
            wrVec(fp, ins.a, x, N); \
            break; \
        }
#define YR_VDIVS(N) \
        { \
            float x[4]; \
            rdVec(fp, ins.b, x, N); \
            const float k = rdF32(fp, ins.c); \
            for (uint32_t i = 0; i < N; i++) { x[i] = x[i] / k; } \
            wrVec(fp, ins.a, x, N); \
            break; \
        }
#define YR_VSCALE(N) \
        { \
            float x[4]; \
            rdVec(fp, ins.b, x, N); \
            const float k = rdF32(fp, ins.c); \
            for (uint32_t i = 0; i < N; i++) { x[i] = x[i] * k; } \
            wrVec(fp, ins.a, x, N); \
            break; \
        }

        for (;;) {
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
            switch (Op(ins.op)) {
                case Op::NOP: break;
                case Op::BREAK: {
                    if (hook_) { hook_(hookUser_, *this, m, fr->func, pc); }
                    bool found = false;
                    for (const ScriptModule::Break& b : m.breaks_) {
                        if (b.func == fr->func && b.pc == pc) {
                            ins = b.original;
                            found = true;
                            break;
                        }
                    }
                    if (!found) { break; }
                    goto redispatch;
                }
                case Op::MOV: fp[ins.a] = fp[ins.b]; break;
                case Op::MOVN: std::memmove(fp + ins.a, fp + ins.b, size_t(ins.c) * 8); break;
                case Op::LOADI: fp[ins.a] = uint32_t(ins.b) | (uint32_t(ins.c) << 16); break;
                case Op::LOADK: fp[ins.a] = m.constants_[uint32_t(ins.b) | (uint32_t(ins.c) << 16)]; break;
                case Op::LOADKN: std::memcpy(fp + ins.a, m.constants_.data() + ins.b, size_t(ins.c) * 8); break;

                case Op::ADD_I32: YR_BIN(rdU32, wrU32, x + y)
                case Op::SUB_I32: YR_BIN(rdU32, wrU32, x - y)
                case Op::MUL_I32: YR_BIN(rdU32, wrU32, x * y)
                case Op::DIV_I32: YR_BIN(rdI32, wrU32, uint32_t(::yr::scripting::div(x, y)))
                case Op::MOD_I32: YR_BIN(rdI32, wrU32, uint32_t(::yr::scripting::mod(x, y)))
                case Op::DIV_U32: YR_BIN(rdU32, wrU32, y == 0 ? 0u : x / y)
                case Op::MOD_U32: YR_BIN(rdU32, wrU32, y == 0 ? x : x % y)
                case Op::AND_I32: YR_BIN(rdU32, wrU32, x & y)
                case Op::OR_I32: YR_BIN(rdU32, wrU32, x | y)
                case Op::XOR_I32: YR_BIN(rdU32, wrU32, x ^ y)
                case Op::SHL_I32: YR_BIN(rdU32, wrU32, x << (y & 31))
                case Op::SHR_I32: YR_BIN(rdI32, wrU32, uint32_t(x >> (y & 31)))
                case Op::SHR_U32: YR_BIN(rdU32, wrU32, x >> (y & 31))
                case Op::NEG_I32: wrU32(fp, ins.a, 0u - rdU32(fp, ins.b)); break;
                case Op::NOT_I32: wrU32(fp, ins.a, ~rdU32(fp, ins.b)); break;
                case Op::EQ_I32: YR_BIN(rdU32, wrBool, x == y)
                case Op::NE_I32: YR_BIN(rdU32, wrBool, x != y)
                case Op::LT_I32: YR_BIN(rdI32, wrBool, x < y)
                case Op::LE_I32: YR_BIN(rdI32, wrBool, x <= y)
                case Op::LT_U32: YR_BIN(rdU32, wrBool, x < y)
                case Op::LE_U32: YR_BIN(rdU32, wrBool, x <= y)

                case Op::ADD_I64: YR_BIN(rdU64, wrU64, x + y)
                case Op::SUB_I64: YR_BIN(rdU64, wrU64, x - y)
                case Op::MUL_I64: YR_BIN(rdU64, wrU64, x * y)
                case Op::DIV_I64: YR_BIN(rdI64, wrU64, uint64_t(::yr::scripting::div(x, y)))
                case Op::MOD_I64: YR_BIN(rdI64, wrU64, uint64_t(::yr::scripting::mod(x, y)))
                case Op::DIV_U64: YR_BIN(rdU64, wrU64, y == 0 ? uint64_t(0) : x / y)
                case Op::MOD_U64: YR_BIN(rdU64, wrU64, y == 0 ? x : x % y)
                case Op::AND_I64: YR_BIN(rdU64, wrU64, x & y)
                case Op::OR_I64: YR_BIN(rdU64, wrU64, x | y)
                case Op::XOR_I64: YR_BIN(rdU64, wrU64, x ^ y)
                case Op::SHL_I64: YR_BIN(rdU64, wrU64, x << (y & 63))
                case Op::SHR_I64: YR_BIN(rdI64, wrU64, uint64_t(x >> (y & 63)))
                case Op::SHR_U64: YR_BIN(rdU64, wrU64, x >> (y & 63))
                case Op::NEG_I64: wrU64(fp, ins.a, uint64_t(0) - rdU64(fp, ins.b)); break;
                case Op::NOT_I64: wrU64(fp, ins.a, ~rdU64(fp, ins.b)); break;
                case Op::EQ_I64: YR_BIN(rdU64, wrBool, x == y)
                case Op::NE_I64: YR_BIN(rdU64, wrBool, x != y)
                case Op::LT_I64: YR_BIN(rdI64, wrBool, x < y)
                case Op::LE_I64: YR_BIN(rdI64, wrBool, x <= y)
                case Op::LT_U64: YR_BIN(rdU64, wrBool, x < y)
                case Op::LE_U64: YR_BIN(rdU64, wrBool, x <= y)

                case Op::ADD_F32: YR_BIN(rdF32, wrF32, x + y)
                case Op::SUB_F32: YR_BIN(rdF32, wrF32, x - y)
                case Op::MUL_F32: YR_BIN(rdF32, wrF32, x * y)
                case Op::DIV_F32: YR_BIN(rdF32, wrF32, x / y)
                case Op::NEG_F32: wrF32(fp, ins.a, -rdF32(fp, ins.b)); break;
                case Op::EQ_F32: YR_BIN(rdF32, wrBool, x == y)
                case Op::NE_F32: YR_BIN(rdF32, wrBool, x != y)
                case Op::LT_F32: YR_BIN(rdF32, wrBool, x < y)
                case Op::LE_F32: YR_BIN(rdF32, wrBool, x <= y)

                case Op::ADD_V2: YR_VEC(2, x[i] + y[i])
                case Op::SUB_V2: YR_VEC(2, x[i] - y[i])
                case Op::MUL_V2: YR_VEC(2, x[i] * y[i])
                case Op::DIV_V2: YR_VEC(2, x[i] / y[i])
                case Op::NEG_V2: YR_VNEG(2)
                case Op::SCALE_V2: YR_VSCALE(2)
                case Op::ADD_V3: YR_VEC(3, x[i] + y[i])
                case Op::SUB_V3: YR_VEC(3, x[i] - y[i])
                case Op::MUL_V3: YR_VEC(3, x[i] * y[i])
                case Op::DIV_V3: YR_VEC(3, x[i] / y[i])
                case Op::NEG_V3: YR_VNEG(3)
                case Op::SCALE_V3: YR_VSCALE(3)
                case Op::ADD_V4: YR_VEC(4, x[i] + y[i])
                case Op::SUB_V4: YR_VEC(4, x[i] - y[i])
                case Op::MUL_V4: YR_VEC(4, x[i] * y[i])
                case Op::DIV_V4: YR_VEC(4, x[i] / y[i])
                case Op::NEG_V4: YR_VNEG(4)
                case Op::SCALE_V4: YR_VSCALE(4)
                case Op::DIVS_V2: YR_VDIVS(2)
                case Op::DIVS_V3: YR_VDIVS(3)
                case Op::DIVS_V4: YR_VDIVS(4)
                case Op::QMUL: {
                    yr::quat q, r;
                    rdVec(fp, ins.b, q.entry, 4);
                    rdVec(fp, ins.c, r.entry, 4);
                    const yr::quat qr = q * r;
                    wrVec(fp, ins.a, qr.entry, 4);
                    break;
                }
                case Op::QROT: {
                    yr::quat q;
                    float v[4];
                    rdVec(fp, ins.b, q.entry, 4);
                    rdVec(fp, ins.c, v, 3);
                    const yr::vec3 r = q.rotate(yr::vec3(v[0], v[1], v[2]));
                    const float o[3] = { r.x, r.y, r.z };
                    wrVec(fp, ins.a, o, 3);
                    break;
                }

                case Op::NOT_B: wrBool(fp, ins.a, !rdBool(fp, ins.b)); break;

                case Op::I32_F32: wrF32(fp, ins.a, float(rdI32(fp, ins.b))); break;
                case Op::U32_F32: wrF32(fp, ins.a, float(rdU32(fp, ins.b))); break;
                case Op::I64_F32: wrF32(fp, ins.a, float(rdI64(fp, ins.b))); break;
                case Op::U64_F32: wrF32(fp, ins.a, float(rdU64(fp, ins.b))); break;
                case Op::F32_I32: wrU32(fp, ins.a, uint32_t(::yr::scripting::toInt32(rdF32(fp, ins.b)))); break;
                case Op::F32_U32: wrU32(fp, ins.a, ::yr::scripting::toUint32(rdF32(fp, ins.b))); break;
                case Op::F32_I64: wrU64(fp, ins.a, uint64_t(::yr::scripting::toInt64(rdF32(fp, ins.b)))); break;
                case Op::F32_U64: wrU64(fp, ins.a, ::yr::scripting::toUint64(rdF32(fp, ins.b))); break;
                case Op::I32_I64: wrU64(fp, ins.a, uint64_t(int64_t(rdI32(fp, ins.b)))); break;
                case Op::U32_U64: wrU64(fp, ins.a, uint64_t(rdU32(fp, ins.b))); break;
                case Op::I64_I32: wrU32(fp, ins.a, uint32_t(rdU64(fp, ins.b))); break;
                case Op::SEXT8: wrU32(fp, ins.a, uint32_t(int32_t(int8_t(uint8_t(fp[ins.b]))))); break;
                case Op::ZEXT8: wrU32(fp, ins.a, uint32_t(uint8_t(fp[ins.b]))); break;
                case Op::SEXT16: wrU32(fp, ins.a, uint32_t(int32_t(int16_t(uint16_t(fp[ins.b]))))); break;
                case Op::ZEXT16: wrU32(fp, ins.a, uint32_t(uint16_t(fp[ins.b]))); break;

                case Op::ADDR: wrPtr(fp, ins.a, fp + ins.b); break;
                case Op::PADD: wrPtr(fp, ins.a, static_cast<char*>(rdPtr(fp, ins.b)) + ins.c); break;
                case Op::LD_I8: {
                    int8_t v;
                    std::memcpy(&v, static_cast<char*>(rdPtr(fp, ins.b)) + ins.c, 1);
                    wrU64(fp, ins.a, uint64_t(int64_t(v)));
                    break;
                }
                case Op::LD_U8: {
                    uint8_t v;
                    std::memcpy(&v, static_cast<char*>(rdPtr(fp, ins.b)) + ins.c, 1);
                    wrU64(fp, ins.a, v);
                    break;
                }
                case Op::LD_I16: {
                    int16_t v;
                    std::memcpy(&v, static_cast<char*>(rdPtr(fp, ins.b)) + ins.c, 2);
                    wrU64(fp, ins.a, uint64_t(int64_t(v)));
                    break;
                }
                case Op::LD_U16: {
                    uint16_t v;
                    std::memcpy(&v, static_cast<char*>(rdPtr(fp, ins.b)) + ins.c, 2);
                    wrU64(fp, ins.a, v);
                    break;
                }
                case Op::LD_32: {
                    uint32_t v;
                    std::memcpy(&v, static_cast<char*>(rdPtr(fp, ins.b)) + ins.c, 4);
                    wrU64(fp, ins.a, v);
                    break;
                }
                case Op::LD_64: std::memcpy(fp + ins.a, static_cast<char*>(rdPtr(fp, ins.b)) + ins.c, 8); break;
                case Op::ST_8: std::memcpy(static_cast<char*>(rdPtr(fp, ins.a)) + ins.c, fp + ins.b, 1); break;
                case Op::ST_16: std::memcpy(static_cast<char*>(rdPtr(fp, ins.a)) + ins.c, fp + ins.b, 2); break;
                case Op::ST_32: std::memcpy(static_cast<char*>(rdPtr(fp, ins.a)) + ins.c, fp + ins.b, 4); break;
                case Op::ST_64: std::memcpy(static_cast<char*>(rdPtr(fp, ins.a)) + ins.c, fp + ins.b, 8); break;
                case Op::LDB: {
                    const uint32_t n = slotsOf(ins.c);
                    fp[ins.a + n - 1] = 0;
                    std::memmove(fp + ins.a, rdPtr(fp, ins.b), ins.c);
                    break;
                }
                case Op::STB: std::memmove(rdPtr(fp, ins.a), fp + ins.b, ins.c); break;

                case Op::VCONSTRUCT: {
                    void* p = rdPtr(fp, ins.a);
                    // 빈 자리는 앞 셈에 넣지 않음(쓰레기).
                    YR_CHARGE_BEGIN(ins.c, nullptr, nullptr);
                    values.construct(ins.c, p);
                    YR_CHARGE_END(ins.c, p, nullptr)
                    break;
                }
                case Op::VCOPY: {
                    void* p = rdPtr(fp, ins.a);
                    void* q = rdPtr(fp, ins.b);
                    // 빈 자리 p 는 앞 셈에 넣지 않음(쓰레기).
                    YR_CHARGE_BEGIN(ins.c, q, nullptr);
                    values.copyConstruct(ins.c, p, q);
                    YR_CHARGE_END(ins.c, p, q)
                    break;
                }
                case Op::VMOVE: {
                    void* p = rdPtr(fp, ins.a);
                    void* q = rdPtr(fp, ins.b);
                    YR_CHARGE_BEGIN(ins.c, q, nullptr);
                    values.moveConstruct(ins.c, p, q);
                    YR_CHARGE_END(ins.c, p, q)
                    break;
                }
                case Op::VCOPY_ASSIGN: {
                    void* p = rdPtr(fp, ins.a);
                    void* q = rdPtr(fp, ins.b);
                    YR_CHARGE_BEGIN(ins.c, p, (p == q ? nullptr : q));
                    values.copyAssign(ins.c, p, q);
                    YR_CHARGE_END(ins.c, p, (p == q ? nullptr : q))
                    break;
                }
                case Op::VMOVE_ASSIGN: {
                    void* p = rdPtr(fp, ins.a);
                    void* q = rdPtr(fp, ins.b);
                    YR_CHARGE_BEGIN(ins.c, p, (p == q ? nullptr : q));
                    values.moveAssign(ins.c, p, q);
                    YR_CHARGE_END(ins.c, p, (p == q ? nullptr : q))
                    break;
                }
                case Op::VDESTROY: {
                    void* p = rdPtr(fp, ins.a);
                    if (budget && values.costly(ins.c)) { budget->used -= values.heap(ins.c, p); }
                    values.destroy(ins.c, p);
                    break;
                }

                case Op::STR_K: {
                    String* p = static_cast<String*>(rdPtr(fp, ins.a));
                    new (p) String(m.strings_[uint32_t(ins.b) | (uint32_t(ins.c) << 16)].view());
                    const uint16_t type = ScriptModuleBuilder::STRING;
                    YR_CHARGE_BEGIN(type, nullptr, nullptr);
                    YR_CHARGE_END(type, p, nullptr)
                    break;
                }
                case Op::STR_CAT: {
                    String* p = static_cast<String*>(rdPtr(fp, ins.a));
                    const String* x = static_cast<const String*>(rdPtr(fp, ins.b));
                    const String* y = static_cast<const String*>(rdPtr(fp, ins.c));
                    new (p) String(x->view() + y->view());
                    const uint16_t type = ScriptModuleBuilder::STRING;
                    YR_CHARGE_BEGIN(type, nullptr, nullptr);
                    YR_CHARGE_END(type, p, nullptr)
                    break;
                }
                case Op::STR_EQ: {
                    const String* x = static_cast<const String*>(rdPtr(fp, ins.b));
                    const String* y = static_cast<const String*>(rdPtr(fp, ins.c));
                    wrBool(fp, ins.a, x->view() == y->view());
                    break;
                }
                case Op::STR_LEN: wrU32(fp, ins.a, uint32_t(static_cast<const String*>(rdPtr(fp, ins.b))->size())); break;

                case Op::JMP: {
                    const int32_t rel = int32_t(uint32_t(ins.b) | (uint32_t(ins.c) << 16));
                    if (rel < 0) { YR_COUNT_STEP(); }
                    pc = uint32_t(int32_t(pc) + 1 + rel);
                    continue;
                }
                case Op::JT:
                case Op::JF: {
                    if (rdBool(fp, ins.a) == (Op(ins.op) == Op::JT)) {
                        const int32_t rel = int32_t(uint32_t(ins.b) | (uint32_t(ins.c) << 16));
                        if (rel < 0) { YR_COUNT_STEP(); }
                        pc = uint32_t(int32_t(pc) + 1 + rel);
                        continue;
                    }
                    break;
                }
#define YR_JUMP_IF(COND) \
                    if (COND) { \
                        const int32_t rel = int32_t(int16_t(ins.c)); \
                        if (rel < 0) { YR_COUNT_STEP(); } \
                        pc = uint32_t(int32_t(pc) + 1 + rel); \
                        continue; \
                    } \
                    break;
                case Op::JLT_I32: YR_JUMP_IF(rdI32(fp, ins.a) < rdI32(fp, ins.b))
                case Op::JLE_I32: YR_JUMP_IF(rdI32(fp, ins.a) <= rdI32(fp, ins.b))
                case Op::JEQ_I32: YR_JUMP_IF(rdU32(fp, ins.a) == rdU32(fp, ins.b))
                case Op::JNE_I32: YR_JUMP_IF(rdU32(fp, ins.a) != rdU32(fp, ins.b))
                case Op::JLTI_I32: YR_JUMP_IF(rdI32(fp, ins.a) < int32_t(int16_t(ins.b)))
                case Op::JLEI_I32: YR_JUMP_IF(rdI32(fp, ins.a) <= int32_t(int16_t(ins.b)))
                case Op::JGTI_I32: YR_JUMP_IF(rdI32(fp, ins.a) > int32_t(int16_t(ins.b)))
                case Op::JGEI_I32: YR_JUMP_IF(rdI32(fp, ins.a) >= int32_t(int16_t(ins.b)))
                case Op::JEQI_I32: YR_JUMP_IF(rdI32(fp, ins.a) == int32_t(int16_t(ins.b)))
                case Op::JNEI_I32: YR_JUMP_IF(rdI32(fp, ins.a) != int32_t(int16_t(ins.b)))
#undef YR_JUMP_IF
                case Op::ADDI_I32: wrU32(fp, ins.a, rdU32(fp, ins.b) + uint32_t(int32_t(int16_t(ins.c)))); break;
                case Op::CALL: {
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
                    continue;
                }
                case Op::RET: {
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
                    frames_.popBack();
                    if (frames_.size() == 0) { return ScriptStatus::OK; }
                    fr = &frames_.back();
                    fn = &m.functions_[fr->func];
                    code = fn->code.data();
                    fp = stack_ + fr->base;
                    pc = fr->pc + 1;
                    continue;
                }
                case Op::NCALL: {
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
                    break;
                }
                case Op::NFIELD: {
                    void* o = rdPtr(fp, ins.b);
                    if (!o) {
                        why = ScriptStatus::NULL_ACCESS;
                        livePc = pc;
                        reportPc = pc;
                        goto abort;
                    }
                    wrPtr(fp, ins.a, m.fieldRefs_[ins.c].address(o));
                    break;
                }
                case Op::PCHECK:
                    if (!rdPtr(fp, ins.a)) {
                        why = ScriptStatus::NULL_ACCESS;
                        livePc = pc;
                        reportPc = pc;
                        goto abort;
                    }
                    break;
                case Op::PGET:
                case Op::PHAS: {
                    const ScriptPartBind& part = m.parts_[ins.c].bind;
                    void* o = (*part.get)(*part.context, *static_cast<const Entity*>(rdPtr(fp, ins.b)));
                    if (Op(ins.op) == Op::PHAS) {
                        wrBool(fp, ins.a, o != nullptr);
                        break;
                    }
                    if (!o) {
                        why = ScriptStatus::NULL_ACCESS;
                        livePc = pc;
                        reportPc = pc;
                        goto abort;
                    }
                    wrPtr(fp, ins.a, o);
                    break;
                }
                case Op::PATTACH:
                case Op::PREMOVE: {
                    // 붙이기·떼기는 엔진(저장소)이 정함 — 훅 안의 떼기는 해석 런타임이 훅 끝까지 값 소멸을 미룸(ScriptRuntime)
                    const ScriptPartBind& part = m.parts_[ins.c].bind;
                    const Entity& e = *static_cast<const Entity*>(rdPtr(fp, ins.a));
                    if (Op(ins.op) == Op::PATTACH) { (void)(*part.add)(*part.context, e); }
                    else if (*part.remove) { (*part.remove)(*part.context, e); }
                    break;
                }
                default: break;
            }
            pc++;
        }

#undef YR_CHARGE_BEGIN
#undef YR_CHARGE_END
#undef YR_COUNT_STEP
#undef YR_BIN
#undef YR_VEC
#undef YR_VNEG
#undef YR_VSCALE
#undef YR_VDIVS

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
