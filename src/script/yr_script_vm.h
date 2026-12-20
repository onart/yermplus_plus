#ifndef YR_SCRIPT_VM_H_
#define YR_SCRIPT_VM_H_

// 해석 단위 VM 코어(spec-51 JR2). 레지스터 바이트코드 VM(Lua 5 꼴) — 목적은 속도가 아니라 코드 배달·가둔 실행이라 이식성 우선
// (switch 디스패치, JIT 없음).
//
//   ScriptModuleBuilder b;                                    // 손·컴파일러(JR3)가 바이트코드를 씀
//   uint32_t f = b.function("sum", b.file("a.yrs"), 1, 4, ScriptModuleBuilder::I32);
//   b.emit(f, ScriptOpcode::LOADI, 1, 0, 0, 3);               // 줄 3
//   …
//   ScriptModule m;
//   String error;
//   if (!b.finish(&m, &error)) { … }                         // 구조 검사(칸 범위·점프·타입·부름)
//   ScriptVm vm(64 * 1024);
//   int32_t arg = 10, ret = 0;
//   ScriptStatus s = vm.call(m, f, &arg, sizeof(arg), &ret, ScriptLimits{}, nullptr);
//
// 값과 칸
// - 프레임은 8바이트 칸 배열이고 값에 태그가 없습니다(타입은 컴파일러가 앎). 스칼라는 칸 하나(i32·u32·bool 은 아래 4·1 바이트, 쓸 때 위는
//   0), vec2 1칸·vec3·vec4·quat 2칸. String·struct 는 C++ 와 같은 배치로 이어진 칸에 놓고 타입 ops(생성·복사·이동·대입·파괴)로 다룹니다.
// - 스택은 16 정렬이고 프레임 기저도 늘 짝수 칸이 되게 컴파일러가 놓아야 합니다(정렬 16 타입 — vec4 — 을 네이티브 ops 에 넘길 때).
//   VM 자신은 memcpy 로만 읽고 쓰므로 정렬을 묻지 않습니다.
// - 값 명령(V*·STR_*)의 피연산자는 "포인터 칸"입니다 — 프레임 안 값이면 ADDR 로, 부품 칸·빌림이면 그 포인터 그대로.
//
// 언어 정의 의미(굽기 쪽 C++ 도 같은 의미로 구움, spec-51 0-1)
// - 정수 넘침은 2의 보수 감기. 시프트 수는 폭으로 나눈 나머지(& 31·& 63). 부호 있는 >> 는 산술.
// - x / 0 = 0, x % 0 = x, MIN / -1 = MIN, MIN % -1 = 0.
// - float → 정수는 0 쪽 자름 + 포화(범위 밖은 끝값), NaN → 0.
// - float 연산은 하나씩(FMA 합침 없음) — 굽기 쪽은 /fp:precise·-ffp-contract=off.
//
// 상한(spec-51 축 4, 부름당)
// - 단계: 뒤로 가는 점프·함수 부름에서만 1 씩 셈. 깊이: 프레임 수. 스택: VM 이 만들 때 정한 바이트. 메모리: ScriptBudget(단위가 나눠 씀) —
//   값 ops 가 바꾼 힙 바이트(heapBytes)를 더하고 뺌. 시간: 단계 256 번마다 시계를 봄.
// - 넘거나 걸리면 그 부름 중단: 함수별 파괴 표대로 살아 있는 값을 안쪽 프레임부터 생성 역순으로 파괴하고, 원본 파일·줄 + 해석 콜 스택을
//   로그(FAILURE)와 lastReport() 에 남깁니다. 반쯤 바뀐 바깥 상태(부품 칸 등)는 되돌리지 않습니다.
//
// 중단 훅(spec-51 축 7, 자리만): ScriptModule::setBreak 가 그 자리 명령을 BREAK 로 바꿔 끼우고 원래 명령을 따로 둡니다. VM 은 BREAK 에서
// 훅을 부른 뒤 원래 명령을 실행합니다. 끼운 자리가 없으면 비용 0 입니다.
//
// 스레드: ScriptVm 하나는 한 스레드에서만. ScriptModule 은 setBreak 중이 아니면 여러 VM 이 함께 읽어도 됩니다.

#include "../core/yr_array.h"
#include "../core/yr_string.h"

#include <cstddef>
#include <cstdint>

/// 해석 단위 핫 리로드(spec-51 JR5b — ScriptRuntime::reload·수명 훅 onReload)를 짓는지. 기본은 NDEBUG 가 아닌 빌드만(개발 빌드),
/// 빌드에서 0·1 로 따로 정할 수 있습니다. 꺼지면 컴파일러가 onReload 를 짓지 않고 reload 는 없습니다.
#ifndef YR_SCRIPT_RELOAD
#   ifdef NDEBUG
#       define YR_SCRIPT_RELOAD 0
#   else
#       define YR_SCRIPT_RELOAD 1
#   endif
#endif

/// 명령 계수(spec-57 JO0 — 실행한 명령의 op 별 수·VM 부름 수, scriptOpStats). 기본 꺼짐, 빌드에서 1 로 켬(unit/scriptperf 의 계수 exe).
/// 꺼지면 VM 코드가 바뀌지 않습니다.
#ifndef YR_SCRIPT_OPSTATS
#   define YR_SCRIPT_OPSTATS 0
#endif

namespace yr {

    /// 명령어. 피연산자 a·b·c(각 16비트)의 뜻은 이름 옆에. s = 프레임 칸, p = 포인터가 든 칸, imm = b | c << 16(32비트), k = 상수 번호.
    /// 비교·변환은 결과 칸 a 에 씁니다. 정수 연산은 감기(부호 없는 연산으로 계산).
    enum class ScriptOpcode : uint16_t {
        NOP,
        /// 중단 훅 자리(setBreak 가 끼움 — 직접 쓰지 않음).
        BREAK,
        /// s[a] = s[b](칸 하나).
        MOV,
        /// s[a..a+c) = s[b..b+c)(칸 c 개, 겹쳐도 됨).
        MOVN,
        /// s[a] = imm(아래 32비트, 위는 0).
        LOADI,
        /// s[a] = 상수[imm](칸 하나).
        LOADK,
        /// s[a..a+c) = 상수[b..b+c).
        LOADKN,

        // 32비트 정수(i32·u32 공통은 _I32): s[a] = s[b] op s[c]
        ADD_I32, SUB_I32, MUL_I32, DIV_I32, MOD_I32, DIV_U32, MOD_U32, AND_I32, OR_I32, XOR_I32, SHL_I32, SHR_I32, SHR_U32,
        /// s[a] = op s[b]
        NEG_I32, NOT_I32,
        EQ_I32, NE_I32, LT_I32, LE_I32, LT_U32, LE_U32,

        // 64비트 정수
        ADD_I64, SUB_I64, MUL_I64, DIV_I64, MOD_I64, DIV_U64, MOD_U64, AND_I64, OR_I64, XOR_I64, SHL_I64, SHR_I64, SHR_U64,
        NEG_I64, NOT_I64,
        EQ_I64, NE_I64, LT_I64, LE_I64, LT_U64, LE_U64,

        // float
        ADD_F32, SUB_F32, MUL_F32, DIV_F32, NEG_F32,
        EQ_F32, NE_F32, LT_F32, LE_F32,

        // vec2·vec3·vec4(성분마다 — quat 의 + - 단항 - 도 V4). SCALE: s[a] = s[b] * float s[c], DIVS: s[a] = s[b] / float s[c]. 칸 폭: V2 1·V3 2·V4 2.
        ADD_V2, SUB_V2, MUL_V2, DIV_V2, NEG_V2, SCALE_V2, DIVS_V2,
        ADD_V3, SUB_V3, MUL_V3, DIV_V3, NEG_V3, SCALE_V3, DIVS_V3,
        ADD_V4, SUB_V4, MUL_V4, DIV_V4, NEG_V4, SCALE_V4, DIVS_V4,
        /// quat: QMUL s[a] = s[b] * s[c](해밀턴 곱), QROT vec3 s[a] = quat s[b] 로 vec3 s[c] 를 돌림(yr::quat::rotate — 굽기와 같은 코드).
        QMUL, QROT,

        /// bool: s[a] = !s[b]
        NOT_B,

        // 변환 s[a] = T(s[b]). F32_* 는 자름 + 포화, NaN → 0. SEXT/ZEXT 는 아래 8·16 비트를 32비트로 늘림(좁은 enum 으로 바꿀 때).
        I32_F32, U32_F32, I64_F32, U64_F32, F32_I32, F32_U32, F32_I64, F32_U64,
        I32_I64, U32_U64, I64_I32, SEXT8, ZEXT8, SEXT16, ZEXT16,

        // 포인터·메모리
        /// s[a] = &s[b]
        ADDR,
        /// s[a] = p[b] + c(바이트)
        PADD,
        /// s[a] = *(T*)(p[b] + c) — 8·16 비트는 부호/0 늘림, 32 는 위 0.
        LD_I8, LD_U8, LD_I16, LD_U16, LD_32, LD_64,
        /// *(T*)(p[a] + c) = s[b]
        ST_8, ST_16, ST_32, ST_64,
        /// s[a..] 의 앞 c 바이트 = p[b] 의 c 바이트 / p[a] 의 c 바이트 = s[b..] 의 앞 c 바이트(vec3 칸처럼 칸 폭과 다른 크기).
        LDB, STB,

        // 값(타입 c). 피연산자는 포인터 칸. 생성 꼴은 빈 자리에 짓고, 대입 꼴은 산 값에 덮음.
        /// 기본 생성 *p[a]
        VCONSTRUCT,
        /// *p[a] = 복사 생성(*p[b]) / 이동 생성 / 복사 대입 / 이동 대입
        VCOPY, VMOVE, VCOPY_ASSIGN, VMOVE_ASSIGN,
        /// 파괴 *p[a]
        VDESTROY,

        // String(포인터 칸)
        /// *p[a] = 문자열 상수[imm] 로 생성
        STR_K,
        /// *p[a] = *p[b] + *p[c] 로 생성
        STR_CAT,
        /// s[a] = *p[b] == *p[c]
        STR_EQ,
        /// s[a] = u32 길이(*p[b])
        STR_LEN,

        // 흐름(imm 은 다음 명령에서 잰 부호 있는 거리)
        JMP,
        /// s[a] 가 참이면 / 거짓이면 점프
        JT, JF,
        /// 함수 b 를 부름. 인자는 s[a..) 에 두고, 부른 함수의 프레임은 s[a] 에서 시작합니다. 돌아오면 반환값이 s[a..) 에.
        CALL,
        /// s[a..) 의 값(함수의 반환 타입)을 프레임 첫 칸으로 옮기고 돌아감(비싼 타입은 이동 생성 뒤 s[a] 파괴). void 면 a 무시.
        /// 정상 길의 지역 파괴는 컴파일러가 RET 앞에 VDESTROY 로 씁니다.
        RET,

        // 엔진(spec-51 JR4). 포인터가 null 이면 그 부름 중단(NULL_ACCESS).
        /// 엔진 부름 b(모듈의 연결 함수 표): 인자는 s[a..)(a 짝수 — yr_script_api.h 의 칸 꼴), 돌아오면 반환값이 s[a..). 단계 하나로 셈.
        NCALL,
        /// s[a] = 칸 주소 표 c(p[b] 객체의 칸).
        NFIELD,
        /// p[a] 가 null 이면 중단(포인터 칸·쓰기 참조 반환을 쓰기 전).
        PCHECK,
        /// s[a] = 부품 표 c 의 객체 주소(Entity *p[b] 에 붙은 것, 없으면 중단) / s[a] = 붙어 있는지(bool).
        /// Entity 자체(값·isAlive·destroy·==)는 엔진 API core 모듈의 타입·연결 함수(VM 은 엔진 ECS 를 모름).
        PGET, PHAS,
        /// 부품 표 c 의 부품을 Entity *p[a] 에 붙임(있으면 그대로 — 빈 엔티티·죽은 부품이면 아무것도 안 함) / 뗌(없으면 아무것도 안 함). JR5b-2.
        PATTACH, PREMOVE,

        // 합친 명령(spec-57 JO3 — 최적화 패스가 짓습니다). 거리 c 는 다음 명령에서 잰 부호 있는 16비트, 뒤로 가면 단계 하나.
        /// s[a] ? s[b](i32 부호 있게) 가 참이면 점프 c
        JLT_I32, JLE_I32, JEQ_I32, JNE_I32,
        /// s[a] ? b(부호 있는 16비트 즉치) 가 참이면 점프 c
        JLTI_I32, JLEI_I32, JGTI_I32, JGEI_I32, JEQI_I32, JNEI_I32,
        /// s[a] = s[b] + c(부호 있는 16비트 즉치, 2^32 로 감김)
        ADDI_I32,

        COUNT_,
    };

    /// 명령 하나(64비트 고정).
    struct ScriptOp {
        uint16_t op = 0;
        uint16_t a = 0;
        uint16_t b = 0;
        uint16_t c = 0;
    };

    /// 비싼 타입의 ops(네이티브 — String·엔진 C++ 타입). heapBytes 만 없어도 되고(메모리 셈에서 0), 나머지는 있어야 합니다.
    struct ScriptTypeOps {
        void (*construct)(void* user, void* at) = nullptr;
        void (*copyConstruct)(void* user, void* at, const void* from) = nullptr;
        /// from 은 옮겨진 채 살아 있음(나중에 파괴).
        void (*moveConstruct)(void* user, void* at, void* from) = nullptr;
        void (*copyAssign)(void* user, void* at, const void* from) = nullptr;
        void (*moveAssign)(void* user, void* at, void* from) = nullptr;
        void (*destroy)(void* user, void* at) = nullptr;
        /// 이 값이 쥔 힙 바이트(메모리 상한 셈).
        size_t (*heapBytes)(void* user, const void* at) = nullptr;
    };

    /// 엔진 연결 함수(yr_script_api.h): base 의 인자 칸 → 엔진 C++ → base 에 반환값.
    using ScriptThunk = void (*)(uint64_t* base);
    /// 칸 주소: 객체 주소 → 그 칸의 주소.
    using ScriptFieldAddress = void* (*)(void* object);
    class Entity;
    /// 부품 찾기(StageRegistry::Part::get 과 같은 꼴): 붙어 있으면 객체 주소, 아니면 nullptr.
    using ScriptPartGet = void* (*)(void* context, const Entity& e);
    /// 붙이기(StageRegistry::Part::add 꼴 — 붙은 객체 주소, 못 붙이면 nullptr)·떼기(Part::remove 꼴).
    using ScriptPartAdd = void* (*)(void* context, const Entity& e);
    using ScriptPartRemove = void (*)(void* context, const Entity& e);
    /// 부품 표 한 줄이 닿는 자리: 등록표 줄(StageRegistry::Part)의 get·add·remove·context 칸 주소. VM 은 쓸 때마다 이 칸을 읽으므로
    /// 줄이 그 자리에서 바뀌면(해석 단위 리로드 — replacePart) 새 기술을 봄. remove 칸이 nullptr 이면 떼기는 아무것도 안 함.
    /// unbound() 는 아직 안 묶인 줄(늘 없음 — 스크립트 부품은 단위가 등록한 뒤 ScriptModule::bindPart 로 묶음).
    struct ScriptPartBind {
        const ScriptPartGet* get = nullptr;
        const ScriptPartAdd* add = nullptr;
        const ScriptPartRemove* remove = nullptr;
        void* const* context = nullptr;
        static ScriptPartBind unbound();
    };
    class ScriptApi;
    struct ScriptApiType;
    struct ScriptApiField;
    struct ScriptApiFunction;

    /// struct 의 칸 하나(오프셋·타입).
    struct ScriptField {
        uint32_t offset = 0;
        uint16_t type = 0;
    };

    /// 결과. OK 말고는 그 부름이 중단됨.
    enum class ScriptStatus : uint8_t {
        OK,
        STEP_LIMIT,
        DEPTH_LIMIT,
        STACK_LIMIT,
        MEMORY_LIMIT,
        TIME_LIMIT,
        /// 검사 안 된 모듈·없는 함수·인자 크기 어긋남·VM 안에서 다시 부름.
        BAD_CALL,
        /// null 포인터 칸·떨어진 부품(getComponent 핸들이 가리키던 부품이 없음, spec-51 JR4).
        NULL_ACCESS,
    };

    /// 부름당 상한. 0 은 끔.
    struct ScriptLimits {
        uint64_t steps = 0;
        uint32_t depth = 0;
        /// ns.
        int64_t timeNs = 0;
    };

    /// 메모리 상한(단위가 여러 부름에 걸쳐 나눠 씀). limit 0 은 끔. used 는 VM 밖에서 만든 값을 안에서 부수면 음수일 수 있음.
    struct ScriptBudget {
        int64_t used = 0;
        int64_t limit = 0;
    };

    /// 해석 부품의 장 칸 하나(spec-51 JR5 — 컴파일러가 적고 ScriptRuntime 이 StageRegistry 칸 기술로 옮김). 중첩 struct 칸은 "a.b" 로 펼침.
    struct ScriptPartField {
        enum class Kind : uint8_t {
            /// 내장 값(bool·int32_t·uint32_t·float·vec2~4·quat·String) — type 이 내장 번호.
            VALUE,
            /// enum — type 은 밑 정수 내장 번호, 이름–값 표.
            ENUM,
            /// Entity(노드 참조) — type 은 엔진 core 의 Entity.
            ENTITY,
        };
        String name;
        /// 판이 오르며 바뀐 옛 이름(@old — 중첩이면 앞 이름과 곱).
        Array<String> oldNames;
        uint32_t offset = 0;
        uint16_t type = 0;
        Kind kind = Kind::VALUE;
        Array<String> enumNames;
        Array<int64_t> enumValues;
    };

    /// 해석 부품 하나(spec-51 JR5). 함수 번호는 없으면 ~0u.
    struct ScriptPartInfo {
        String name;
        /// 부품 struct 의 모듈 타입 번호.
        uint16_t type = 0;
        uint32_t size = 0;
        uint32_t align = 1;
        Array<ScriptPartField> fields;
        /// 칸 초깃값을 짓는 숨은 함수 "Part::$init"(self 포인터 하나 — 0 으로 채운 빈 자리에 지음, 단계·부름 없음).
        uint32_t init = ~0u;
        /// 수명 훅: update(self, float dt, Entity* e)·onReady(self, Entity* e)·onDestroy(self, Entity* e)·onReload(self, Entity* e — 리로드가 칸을
        /// 옮긴 뒤, YR_SCRIPT_RELOAD 빌드만).
        uint32_t update = ~0u;
        uint32_t onReady = ~0u;
        uint32_t onDestroy = ~0u;
        uint32_t onReload = ~0u;
    };

    class ScriptVm;
    class ScriptModuleBuilder;
    /// 타입 ops 를 struct 칸까지 펼치는 cpp 안 꼴.
    class ScriptValues;

    /// 검사를 마친 바이트코드 모듈. ScriptModuleBuilder::finish 로만 채웁니다.
    class ScriptModule {
    public:
        ScriptModule() = default;
        ScriptModule(ScriptModule&&) = default;
        ScriptModule& operator=(ScriptModule&&) = default;

        bool valid() const { return valid_; }
        uint32_t functionCount() const { return uint32_t(functions_.size()); }
        /// 이름으로 함수 번호(없으면 ~0u).
        uint32_t findFunction(StringView name) const;
        /// 함수 func 의 pc 자리에 중단을 끼우거나(on) 뺌. 자리가 없으면 false. 이미 그 상태면 true.
        bool setBreak(uint32_t func, uint32_t pc, bool on);
        /// 원본 해시(컴파일러가 적음 — 기기 캐시가 원본이 그대로인지 맞대는 데 씀).
        uint64_t sourceHash() const { return sourceHash_; }

        /// 해석 부품(spec-51 JR5).
        uint32_t partCount() const { return uint32_t(partInfos_.size()); }
        const ScriptPartInfo& partInfo(uint32_t i) const { return partInfos_[i]; }
        /// 부품 표(PGET·PHAS·PATTACH·PREMOVE 가 쓰는 줄): 모듈 이름(빈 글자 = 같은 단위의 스크립트 부품)·이름, 그리고 묶기(JR5b-2 —
        /// 스크립트 부품 줄은 단위가 등록한 뒤 등록표 줄 칸 주소로. 다 채운 bind 만 받음).
        uint32_t partRefCount() const;
        StringView partRefModule(uint32_t i) const;
        StringView partRefName(uint32_t i) const;
        bool bindPart(uint32_t i, const ScriptPartBind& bind);
        /// 모듈 타입 type 의 값 ops(호스트가 부품 저장소에서 씀 — VM 의 V* 명령과 같은 뜻). construct 는 0 채움 + 비싼 칸 생성
        /// (칸 초깃값은 init 함수가 씀). heapBytes 는 메모리 셈에 쓰는 힙 바이트.
        void constructValue(uint16_t type, void* at) const;
        void moveConstructValue(uint16_t type, void* at, void* from) const;
        void destroyValue(uint16_t type, void* at) const;
        int64_t heapBytes(uint16_t type, const void* at) const;

        /// 기기 캐시용 바이트(spec-51 JR3 — 내부 꼴, 판 호환 없음). 끼운 중단은 원래 명령으로 씁니다.
        /// 엔진 타입·연결 함수·칸 주소·부품은 이름으로 씀(JR4). apiType 아닌 네이티브 타입(손으로 만든 것)이 든 모듈은 못 씀(false).
        bool save(Array<uint8_t>* out) const;
        /// save 한 바이트를 읽어 다시 검사(finish 와 같은 검사)까지 마칩니다. 머리(형식 판·명령 수·포인터 폭)가 다르거나
        /// 본문 체크섬이 어긋나거나(깨짐) 검사에 걸리면 false 이고 이 모듈은 빈 채(valid() false)가 됩니다.
        /// 체크섬은 우연한 깨짐을 막을 뿐 일부러 고친 바이트를 막지는 못함 — 캐시는 기기 안 원본에서 지은 것만 믿음.
        /// 엔진 이름은 api 로 다시 묶음(없거나 찾을 수 없으면·크기가 다르면 false — 엔진 판이 바뀌면 원본에서 다시 컴파일).
        bool load(const uint8_t* bytes, size_t size, const ScriptApi* api = nullptr);

    private:
        friend class ScriptVm;
        friend class ScriptModuleBuilder;
        friend class ScriptValues;
        friend class ScriptOptimizer;

        struct Type {
            uint32_t size = 0;
            uint32_t align = 1;
            /// 비싼 네이티브 타입만(나머지 nullptr).
            const ScriptTypeOps* ops = nullptr;
            void* user = nullptr;
            /// struct: 비싼 칸만(오프셋 순). 비면 싼 타입(memcpy).
            Array<ScriptField> fields;
            String name;
            /// 엔진 API 타입이면 그 모듈 이름(save·load 가 이름으로 다시 묶음).
            String apiModule;
            bool struct_ = false;
            /// ops 가 있거나 비싼 칸이 있음.
            bool costly = false;
        };
        struct Line {
            uint32_t pc = 0;
            uint32_t line = 0;
        };
        /// pc 가 [begin, end) 에 있을 때 살아 있는 값(중단 때 파괴). pc 는 "다음에 실행할 명령".
        struct Live {
            uint32_t begin = 0;
            uint32_t end = 0;
            uint16_t slot = 0;
            uint16_t type = 0;
        };
        struct Function {
            String name;
            uint32_t file = 0;
            uint16_t paramSlots = 0;
            uint16_t frameSlots = 0;
            /// 0xFFFF 는 void.
            uint16_t retType = 0xFFFF;
            Array<ScriptOp> code;
            Array<Line> lines;
            Array<Live> live;
        };
        struct Break {
            uint32_t func = 0;
            uint32_t pc = 0;
            ScriptOp original;
        };

        /// 엔진 부름(NCALL b).
        struct Native {
            String module, owner, name, type;
            ScriptThunk thunk = nullptr;
            /// 인자 칸 수(a 부터).
            uint16_t argSlots = 0;
            /// 반환 타입(VOID 0xFFFF) — retPointer 면 무시하고 포인터 칸 하나.
            uint16_t retType = 0xFFFF;
            bool retPointer = false;
            /// 연결 함수가 파괴하는 비싼 값 인자(칸 자리·타입) — 메모리 셈에서 뺌.
            Array<ScriptField> costlyArgs;
        };
        /// 칸 주소(NFIELD c).
        struct FieldRef {
            String module, owner, name;
            ScriptFieldAddress address = nullptr;
        };
        /// 부품(PGET·PHAS·PATTACH·PREMOVE c).
        struct PartRef {
            /// 엔진 API 타입(모듈·온 이름 "yr::StageTransform") — load 가 그 typeId 로 등록표에서 다시 찾음.
            /// module 이 비면 같은 단위의 스크립트 부품(name = 부품 이름) — load 는 안 묶인 채로 두고 단위가 묶음.
            String module, name;
            ScriptPartBind bind;
        };

        Array<Type> types_;
        Array<Native> natives_;
        Array<FieldRef> fieldRefs_;
        Array<PartRef> parts_;
        Array<Function> functions_;
        Array<uint64_t> constants_;
        Array<String> strings_;
        Array<String> files_;
        Array<Break> breaks_;
        Array<ScriptPartInfo> partInfos_;
        uint64_t sourceHash_ = 0;
        bool valid_ = false;
    };

    /// 모듈을 짓습니다. 내장 타입은 처음부터 아래 번호에 있습니다.
    class ScriptModuleBuilder {
    public:
        enum Builtin : uint16_t { BOOL, I8, U8, I16, U16, I32, U32, I64, U64, F32, VEC2, VEC3, VEC4, QUAT, STRING, BUILTIN_COUNT };
        static constexpr uint16_t VOID = 0xFFFF;

        ScriptModuleBuilder();

        uint32_t file(StringView path);
        /// 비싼 네이티브 타입(ops 는 모듈보다 오래 살아야 함).
        uint16_t nativeType(StringView name, uint32_t size, uint32_t align, const ScriptTypeOps* ops, void* user);
        /// 엔진 API 타입(yr_script_api.h — 모듈 module 의 t). 싼 타입(ops 없음)도 이름을 남겨 save·load 가 다시 묶음. 같은 것은 한 번.
        uint16_t apiType(StringView module, const ScriptApiType& t);
        /// 엔진 부름 표 한 줄(NCALL b). costlyArgs 는 연결 함수가 파괴하는 비싼 값 인자의 칸 자리·타입.
        uint32_t native(StringView module, const ScriptApiFunction& f, uint16_t argSlots, uint16_t retType, bool retPointer, const ScriptField* costlyArgs,
                        uint32_t costlyCount);
        /// 칸 주소 표 한 줄(NFIELD c). 같은 것은 한 번.
        uint32_t field(StringView module, const ScriptApiField& f);
        /// 부품 표 한 줄(PGET·PHAS c — 엔진 API 타입 module·name 의 부품). 같은 것은 한 번.
        /// module 이 비면 같은 단위의 스크립트 부품 name(bind 는 보통 ScriptPartBind::unbound()).
        uint32_t part(StringView module, StringView name, const ScriptPartBind& bind);
        /// struct(C++ 와 같은 배치). 칸은 모두 적어도 되고 싼 칸은 버립니다(기본 생성은 0 채움 + 비싼 칸 생성 — 기본값은 컴파일러가 씀).
        uint16_t structType(StringView name, uint32_t size, uint32_t align, const ScriptField* fields, uint32_t count);
        /// 상수 칸 하나 / n 개(이어서) — 첫 번호.
        uint32_t constant(uint64_t raw);
        uint32_t constants(const void* bytes, uint32_t size);
        uint32_t string(StringView s);
        /// 함수 머리. 몸은 emit 으로. 반환 타입은 칸 0 부터 놓임(retType 의 칸 수 ≤ frameSlots).
        uint32_t function(StringView name, uint32_t file, uint16_t paramSlots, uint16_t frameSlots, uint16_t retType);
        /// 함수의 프레임 칸 수를 고침(컴파일러가 함수를 먼저 다 선언하고 몸을 지은 뒤 정할 때).
        void setFrameSlots(uint32_t func, uint16_t frameSlots);
        /// 명령 하나를 붙이고 그 pc 를 돌려줌. line 이 앞 명령과 다르면 줄 표에 넣음.
        uint32_t emit(uint32_t func, ScriptOpcode op, uint16_t a, uint16_t b, uint16_t c, uint32_t line);
        /// imm 을 쓰는 명령(LOADI·LOADK·STR_K·점프).
        uint32_t emitImm(uint32_t func, ScriptOpcode op, uint16_t a, uint32_t imm, uint32_t line);
        /// 점프 pc 의 거리를 target 으로 고침.
        void patchJump(uint32_t func, uint32_t pc, uint32_t target);
        /// 다음에 붙일 명령의 pc.
        uint32_t here(uint32_t func) const;
        /// 파괴 표 한 줄: 칸 slot 의 비싼 값이 [begin, end) 에서 산다(begin = 지은 명령 + 1, end = 부순 명령 + 1).
        void live(uint32_t func, uint16_t slot, uint16_t type, uint32_t begin, uint32_t end);
        /// 함수 func 몸을 최적화(spec-57 JO2 — 컴파일러가 몸을 다 지은 뒤 부름. 손으로 지은 모듈은 부르지 않으면 그대로).
        /// 임시에 계산한 뒤 MOV 로 옮기는 것을 바로 대상에 쓰기·복사 전파·죽은 쓰기 없애기, 빈 명령을 빼고 점프·줄 표·파괴 표를 다시 매김.
        /// 실행 결과·단계 셈·중단 보고는 그대로(점프·부름은 지우지 않음). ADDR 로 주소가 나간 칸·파괴 표의 칸은 건드리지 않음.
        void optimize(uint32_t func);
        /// 해석 부품 기술 한 줄(finish 가 타입·함수 번호·칸 범위를 검사).
        void partInfo(ScriptPartInfo&& info);
        /// 원본 해시(ScriptModule::sourceHash).
        void setSourceHash(uint64_t hash) { m_.sourceHash_ = hash; }
        /// 검사하고 모듈로 옮깁니다(빌더는 비워짐). 실패하면 error 에 첫 까닭.
        bool finish(ScriptModule* out, String* error);

    private:
        friend class ScriptModule;
        ScriptModule m_;
        bool failed_ = false;
        String failReason_;
    };

    /// 중단 훅. module·func·pc 는 BREAK 자리.
    using ScriptBreakHook = void (*)(void* user, ScriptVm& vm, const ScriptModule& module, uint32_t func, uint32_t pc);

#if YR_SCRIPT_OPSTATS
    /// 실행한 명령 수(op 별 — BREAK 자리는 BREAK 와 원래 명령 둘 다)와 ScriptVm::call 수. 모든 VM 이 함께 셈(한 스레드에서만 — 시험용).
    /// 명령 자리 하나의 실행 수(JO3 고르기 — 합칠 꼴의 몫을 잼). code 는 그 함수 명령 배열의 주소(같은 함수끼리 묶는 열쇠).
    struct ScriptPcStat {
        const void* code;
        uint32_t func;
        uint32_t pc;
        ScriptOp op;
        uint64_t hits;
    };
    struct ScriptOpStats {
        uint64_t ops[size_t(ScriptOpcode::COUNT_)];
        uint64_t calls;
        /// 자리별 실행 수(열린 주소 해시 — 빈 칸은 code 가 nullptr). 차면 pcFull 이 서고 더는 안 셈.
        ScriptPcStat pcs[4096];
        bool pcFull;
    };
    /// 전역 계수. 0 으로 지워(memset) 다시 셉니다.
    ScriptOpStats& scriptOpStats();
    /// op 이름(열거자 이름 그대로). 범위 밖이면 "?".
    const char* scriptOpcodeName(ScriptOpcode op);
#endif

    /// ScriptVm::callEach 의 차례(spec-57 JO4b): 앞 부름의 뒤처리를 하고, 다음 부름의 인자를 args(8칸 = 64 바이트까지)에 채워
    /// argBytes 에 적습니다. 끝이면 false. 부르는 동안 VM 은 부름 중이 아니라(busy false) 안에서 다른 call 을 해도 됩니다.
    using ScriptNext = bool (*)(void* user, uint64_t* args, uint32_t* argBytes);

    class ScriptVm {
    public:
        /// stackBytes 만큼의 스택을 미리 잡습니다(자라지 않음 — 넘으면 STACK_LIMIT).
        explicit ScriptVm(uint32_t stackBytes);
        ~ScriptVm();
        ScriptVm(const ScriptVm&) = delete;
        ScriptVm& operator=(const ScriptVm&) = delete;

        /// 지금 부름 중인지(그 동안 call 은 BAD_CALL).
        bool busy() const { return running_; }
        /// 함수 func 을 부릅니다. args 의 argBytes(함수의 paramSlots * 8 이하)를 첫 칸들에 놓고, OK 면 반환값을 result 에 짓습니다
        /// (비싼 타입은 이동 생성 — 부수는 것은 부른 쪽). 실패면 result 는 건드리지 않습니다. budget 은 nullptr 이면 메모리 상한 없음.
        ScriptStatus call(const ScriptModule& module, uint32_t func, const void* args, uint32_t argBytes, void* result,
                          const ScriptLimits& limits, ScriptBudget* budget);

        /// 반환값 없는 함수 func 을 next 가 주는 인자마다 차례로 부릅니다 — VM 에 한 번 들어가 부름마다 프레임만 다시 지음(훅 고정 비용).
        /// 부름마다 call 과 같음: 단계·시간 상한은 부름마다 새로 세고, 멈추면 그 부름만 풀고(보고·파괴) 그 까닭으로 돌아옵니다.
        /// 남은 것은 다시 callEach 로 이어 돕니다(next 가 이어 줌). 모두 OK 면 OK.
        ScriptStatus callEach(const ScriptModule& module, uint32_t func, ScriptNext next, void* user, const ScriptLimits& limits,
                              ScriptBudget* budget);

        void setBreakHook(ScriptBreakHook hook, void* user);
        /// 마지막 중단 보고(까닭·파일:줄·콜 스택). OK 면 그대로 둠.
        const String& lastReport() const { return report_; }
        /// 마지막 부름이 센 단계.
        uint64_t lastSteps() const { return steps_; }

    private:
        struct Frame {
            uint32_t func = 0;
            uint32_t pc = 0;
            uint32_t base = 0;
        };

        ScriptStatus run(const ScriptModule& m, const ScriptLimits& limits, ScriptBudget* budget);
        /// 중단: 파괴 표를 볼 pc(안쪽 프레임 — 다음에 실행할 명령)와 보고할 pc.
        void unwind(const ScriptModule& m, ScriptStatus why, uint32_t livePc, uint32_t reportPc, ScriptBudget* budget);

        uint64_t* stack_ = nullptr;
        uint32_t stackSlots_ = 0;
        Array<Frame> frames_;
        String report_;
        uint64_t steps_ = 0;
        ScriptBreakHook hook_ = nullptr;
        void* hookUser_ = nullptr;
        /// callEach 동안만(run 의 바깥 RET 이 다음 부름으로 이어 감).
        ScriptNext eachNext_ = nullptr;
        void* eachUser_ = nullptr;
        bool running_ = false;
    };

}

#endif
