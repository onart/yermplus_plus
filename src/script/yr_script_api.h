#ifndef YR_SCRIPT_API_H_
#define YR_SCRIPT_API_H_

// 해석 단위의 엔진 API(spec-51 JR4). 해석 단위가 부를 수 있는 엔진 C++ 의 구운 표(시그니처·연결 함수·칸·타입)와 권한 표.
//
//   구운 표   tools/yr_scripting --api 가 엔진 모듈 표(src/yr_modules.json)의 헤더를 clang 으로 읽어 src/script/gen/ 에 쓰고 저장소에 넣음
//             (엔진 빌드는 clang·도구가 필요 없음 — 헤더와 어긋나면 시험이 잡음). 모듈마다 ScriptApiModule 하나.
//   ScriptApi         구운 표 모두 + 부품 찾기용 등록표(getComponent). ScriptCompiler::setApi 와 ScriptModule::load 가 받음.
//   ScriptPermissions 단위에 붙는 권한(연 모듈·뺀 심볼·바깥 꼬리표·상한). 기본 표 delivered()(배달 — 넓음)·modded()(모드 — 바깥 빼고 상한).
//
// 연결 함수(ScriptThunk)의 칸 꼴 — 컴파일러(yr_script_compiler.cpp)와 아래 템플릿이 같은 규칙을 씀(scriptArgSlot):
// - 인자는 base 칸부터 차례로. 메서드면 칸 0 이 객체 포인터(self). 정렬이 8 보다 큰 값은 짝수 칸에서 시작.
// - 값·const 참조 인자는 값을 칸에 놓음(크기는 (sizeof + 7) / 8 칸). 쓰기 참조(T&)는 포인터 칸 하나. StringView 인자는 String 값.
// - 연결 함수는 인자 값을 다 쓴 뒤 스스로 파괴하고(옮겨진 셈), 반환값을 base 에 지음(칸들은 먼저 0). const T& 반환은 복사,
//   쓰기 참조(T&) 반환은 포인터 칸(식 안 임시 — 컴파일러가 지역에 담지 않음), StringView 반환은 String.
// - 포인터·&&·가변 인자·템플릿·연산자는 표에 들지 않음(생성기가 거름).

#include "../core/yr_array.h"
#include "../core/yr_string.h"
#include "yr_script_bundle.h"   // ScriptKey(권한 표 signers)
#include "yr_script_vm.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <type_traits>
#include <utility>

namespace yr {

    class StageRegistry;

    // ScriptThunk·ScriptFieldAddress 는 yr_script_vm.h.

    struct ScriptApiType {
        enum Flag : uint8_t {
            /// 지역·칸에 값으로 담을 수 있음(복사 생성·대입·파괴가 됨).
            VALUE = 1,
            /// 기본 생성이 됨.
            DEFAULT = 2,
            /// YR_SCRIPT_OUTSIDE.
            OUTSIDE = 4,
        };
        /// 온 이름("yr::Transform").
        const char* name;
        /// "class"·"struct"·"union"·"enum"·"alias".
        const char* kind;
        /// alias 의 대상 qualType(아니면 "").
        const char* target;
        uint32_t size;
        uint32_t align;
        /// 비싼 값(기본 생성이 0 채움이 아니거나 복사가 memcpy 가 아님)의 ops, 아니면 nullptr.
        const ScriptTypeOps* ops;
        /// typeId<T>()(부품 찾기 — StageRegistry::findType).
        size_t (*typeId)();
        uint8_t flags;
    };

    struct ScriptApiField {
        /// record 의 온 이름.
        const char* owner;
        const char* name;
        /// clang qualType(선언 자리 이름 그대로 — owner 의 범위에서 풂).
        const char* type;
        ScriptFieldAddress address;
    };

    struct ScriptApiFunction {
        enum Flag : uint8_t {
            STATIC = 1,
            OUTSIDE = 2,
        };
        /// 메서드면 record 의 온 이름, 함수면 "".
        const char* owner;
        /// 함수는 온 이름, 메서드는 이름만.
        const char* name;
        /// clang qualType("quat (const vec3 &, float)").
        const char* type;
        ScriptThunk thunk;
        uint8_t flags;
    };

    struct ScriptApiModule {
        const char* name;
        const ScriptApiType* types;
        uint32_t typeCount;
        const ScriptApiField* fields;
        uint32_t fieldCount;
        const ScriptApiFunction* functions;
        uint32_t functionCount;
    };

    /// 구운 모듈 표(생성 파일 gen/yr_script_api_modules.cpp — 엔진 빌드에 듦).
    const ScriptApiModule* const* scriptApiModules(uint32_t* count);

    /// 해석 단위가 보는 엔진 API.
    class ScriptApi {
    public:
        /// 모듈 표(보통 scriptApiModules — 시험은 손으로 만든 표)와 부품(getComponent<T>) 찾기용 등록표(없으면 부품에 못 닿음).
        /// 표와 등록표는 ScriptApi 보다 오래 살아야 함.
        ScriptApi(const ScriptApiModule* const* modules, uint32_t count, const StageRegistry* registry);

        uint32_t moduleCount() const { return count_; }
        const ScriptApiModule& module(uint32_t i) const { return *modules_[i]; }
        const ScriptApiModule* findModule(StringView name) const;
        /// 모듈 이름·owner·name·qualType 이 같은 함수(캐시 바이트 다시 묶기). 없으면 nullptr.
        const ScriptApiFunction* findFunction(StringView module, StringView owner, StringView name, StringView type) const;
        const ScriptApiField* findField(StringView module, StringView owner, StringView name) const;
        const ScriptApiType* findType(StringView module, StringView name) const;
        const StageRegistry* registry() const { return registry_; }
        /// 타입 t 의 부품 찾기(등록표에 typeId 로) — 그 등록 줄의 칸 주소(ScriptPartBind). 없으면 false.
        bool findPart(const ScriptApiType& t, ScriptPartBind* out) const;
        /// 표의 지문(FNV-1a 64): 모듈·타입(이름·꼴·대상·크기·정렬·꼬리표)·칸·함수(owner·이름·qualType·꼬리표)를 차례대로.
        /// 기기 캐시(ScriptUnit::saveCache)의 열쇠에 들어 엔진 표가 바뀌면 다시 컴파일하게 합니다.
        uint64_t fingerprint() const;

    private:
        const ScriptApiModule* const* modules_ = nullptr;
        uint32_t count_ = 0;
        const StageRegistry* registry_ = nullptr;
    };

    /// 단위에 붙는 권한 표(spec-51 축 1·2·4). 엔진 모듈 이름으로 열고 그 안에서 심볼을 뺌.
    struct ScriptPermissions {
        /// 모든 모듈을 엶(modules 무시).
        bool allModules = false;
        /// 연 모듈(yr_modules.json 이름).
        Array<String> modules;
        /// 뺀 심볼: 함수 온 이름("yr::foo")·메서드 "owner::name"·타입 온 이름(그 타입이 든 시그니처·칸·메서드 모두).
        Array<String> removed;
        /// YR_SCRIPT_OUTSIDE 꼬리표 달린 것도 엶.
        bool outside = false;
        /// 부름당 상한(0 은 끔).
        ScriptLimits limits;
        /// 단위 메모리 상한(바이트, 0 은 끔).
        int64_t memory = 0;
        /// 상한을 이 횟수보다 많이 넘으면 단위 내림(0 은 끔 — 단위 싣기 JR5 가 셈).
        uint32_t strikes = 0;
        /// 원본 묶음 서명 공개 키(앱이 줌). 비어 있으면 서명을 보지 않고, 있으면 단위의 원본은 모두 그중 한 키로 서명된 묶음(addBundle)이어야
        /// 실림 — addSource 원본도 load 가 거부. 캐시 열쇠 밖(서명은 캐시를 쓰기 전에 봄).
        Array<ScriptKey> signers;

        /// 배달(우리가 서명한 코드): 모든 모듈·바깥 꼬리표도 엶, 상한 끔.
        static ScriptPermissions delivered();
        /// 모드(남이 쓴 코드): 모든 모듈, 바깥 꼬리표는 뺌, 상한 켬(단계 1000 만·깊이 128·메모리 64 MiB·내림 3 번).
        static ScriptPermissions modded();

        /// 깊은 복사(String·Array 는 복사 생성이 없음).
        ScriptPermissions clone() const;

        bool moduleOpen(StringView module) const;
        /// 심볼 symbol(함수 온 이름·"owner::name"·타입 온 이름)이 뺀 것인지.
        bool symbolRemoved(StringView symbol) const;
    };

    /// 인자 칸 배치: 앞 인자 끝 칸 at 에서 정렬 align 인 값이 시작하는 칸.
    constexpr uint32_t scriptArgSlot(uint32_t at, size_t align) { return align > 8 ? (at + 1u) & ~1u : at; }
    /// 값 하나의 칸 수.
    constexpr uint32_t scriptSlotsOf(size_t size) { return uint32_t((size + 7u) / 8u); }

    namespace scriptapi {

        template<class T> using Bare = std::remove_cv_t<std::remove_reference_t<T>>;

        /// 인자 타입 A 를 칸에 두는 꼴.
        template<class A> struct ArgOf {
            /// 칸에 놓인 값의 타입.
            using Stored = Bare<A>;
            /// 쓰기 참조(포인터 칸).
            static constexpr bool POINTER = std::is_lvalue_reference_v<A> && !std::is_const_v<std::remove_reference_t<A>>;
            static constexpr uint32_t SLOTS = POINTER ? 1u : scriptSlotsOf(sizeof(Stored));
            static constexpr size_t ALIGN = POINTER ? alignof(void*) : alignof(Stored);
            static constexpr bool OK = !std::is_pointer_v<Bare<A>> && !std::is_rvalue_reference_v<A>;
            static decltype(auto) get(uint64_t* at) {
                if constexpr (POINTER) {
                    Stored* p = nullptr;
                    std::memcpy(&p, at, sizeof(p));
                    return static_cast<A>(*p);
                } else if constexpr (std::is_reference_v<A>) {
                    return static_cast<Stored&>(*std::launder(reinterpret_cast<Stored*>(at)));
                } else {
                    // 값 인자: 칸의 값을 옮겨 넘김(뒤에 done 이 옮겨진 껍데기를 파괴)
                    return static_cast<Stored&&>(*std::launder(reinterpret_cast<Stored*>(at)));
                }
            }
            static void done(uint64_t* at) {
                if constexpr (!POINTER && !std::is_trivially_destructible_v<Stored>) { std::launder(reinterpret_cast<Stored*>(at))->~Stored(); }
            }
        };
        /// StringView 인자는 String 값으로 받음.
        template<> struct ArgOf<StringView> {
            using Stored = String;
            static constexpr bool POINTER = false;
            static constexpr uint32_t SLOTS = scriptSlotsOf(sizeof(String));
            static constexpr size_t ALIGN = alignof(String);
            static constexpr bool OK = true;
            static StringView get(uint64_t* at) { return std::launder(reinterpret_cast<String*>(at))->view(); }
            static void done(uint64_t* at) { std::launder(reinterpret_cast<String*>(at))->~String(); }
        };
        template<> struct ArgOf<const StringView&> : ArgOf<StringView> {};

        template<uint32_t N> struct Offsets {
            uint32_t at[N + 1];
        };
        /// 인자들의 칸 자리(first 부터 — 메서드는 1).
        template<class... A> constexpr Offsets<sizeof...(A)> offsets(uint32_t first) {
            Offsets<sizeof...(A)> o{};
            const uint32_t slots[] = { 0u, ArgOf<A>::SLOTS... };
            const size_t aligns[] = { size_t(8), ArgOf<A>::ALIGN... };
            uint32_t at = first;
            for (uint32_t i = 0; i < sizeof...(A); ++i) {
                at = scriptArgSlot(at, aligns[i + 1]);
                o.at[i] = at;
                at += slots[i + 1];
            }
            o.at[sizeof...(A)] = at;
            return o;
        }

        /// 반환값 R 을 base 에.
        template<class R> struct RetOf {
            static constexpr bool POINTER = std::is_lvalue_reference_v<R> && !std::is_const_v<std::remove_reference_t<R>>;
            /// const String& 반환은 글을 복사(String 은 복사 생성이 없음 — clone 과 같음).
            static constexpr bool STRING_REF = std::is_reference_v<R> && !POINTER && std::is_same_v<Bare<R>, String>;
            /// 값 반환은 옮겨 담고, const 참조 반환은 복사.
            static constexpr bool OK = !std::is_pointer_v<Bare<R>> && !std::is_rvalue_reference_v<R> &&
                                       (POINTER || std::is_void_v<R> || STRING_REF ||
                                        (std::is_reference_v<R> ? std::is_copy_constructible_v<Bare<R>> : std::is_move_constructible_v<Bare<R>>));
        };

        template<class R> void put(uint64_t* base, R&& r) {
            using V = Bare<R>;
            if constexpr (RetOf<R>::POINTER) {
                V* p = &r;
                std::memcpy(base, &p, sizeof(p));
            } else if constexpr (std::is_same_v<V, StringView>) {
                std::memset(base, 0, scriptSlotsOf(sizeof(String)) * 8u);
                new (base) String(r);
            } else {
                std::memset(base, 0, scriptSlotsOf(sizeof(V)) * 8u);
                new (base) V(std::forward<R>(r));
            }
        }

        /// 인자 칸 FIRST 부터(메서드는 1 — 칸 0 이 self) 읽어 call 을 부르고, 인자를 파괴한 뒤 반환값을 base 에.
        template<uint32_t FIRST, class R, class... A, class Call, size_t... I>
        void invoke(uint64_t* base, const Call& call, std::index_sequence<I...>) {
            constexpr Offsets<sizeof...(A)> OFFSETS = offsets<A...>(FIRST);
            if constexpr (std::is_void_v<R>) {
                call(ArgOf<A>::get(base + OFFSETS.at[I])...);
                (ArgOf<A>::done(base + OFFSETS.at[I]), ...);
            } else if constexpr (RetOf<R>::POINTER) {
                R r = call(ArgOf<A>::get(base + OFFSETS.at[I])...);
                (ArgOf<A>::done(base + OFFSETS.at[I]), ...);
                put<R>(base, r);
            } else if constexpr (RetOf<R>::STRING_REF) {
                String r(call(ArgOf<A>::get(base + OFFSETS.at[I])...).view());
                (ArgOf<A>::done(base + OFFSETS.at[I]), ...);
                put<String>(base, static_cast<String&&>(r));
            } else {
                Bare<R> r = call(ArgOf<A>::get(base + OFFSETS.at[I])...);
                (ArgOf<A>::done(base + OFFSETS.at[I]), ...);
                put<Bare<R>>(base, static_cast<Bare<R>&&>(r));
            }
        }

        template<class Self> Self* selfOf(const uint64_t* base) {
            Self* self = nullptr;
            std::memcpy(&self, base, sizeof(self));
            return self;
        }

        /// 생성 파일이 쓰는 꼴: Thunk<static_cast<R (*)(A...)>(&f)>::get() — 표에 못 드는 시그니처면 nullptr.
        template<auto F> struct Thunk {
            static constexpr ScriptThunk get() { return nullptr; }
        };
        template<class R, class... A, R (*F)(A...)> struct Thunk<F> {
            static void run(uint64_t* base) {
                invoke<0, R, A...>(base, [](auto&&... a) -> decltype(auto) { return F(static_cast<decltype(a)&&>(a)...); },
                                   std::index_sequence_for<A...>{});
            }
            static constexpr ScriptThunk get() {
                if constexpr (RetOf<R>::OK && (ArgOf<A>::OK && ...)) { return &run; }
                else { return nullptr; }
            }
        };
        template<class R, class C, class... A, R (C::*F)(A...)> struct Thunk<F> {
            static void run(uint64_t* base) {
                C* self = selfOf<C>(base);
                invoke<1, R, A...>(base, [self](auto&&... a) -> decltype(auto) { return (self->*F)(static_cast<decltype(a)&&>(a)...); },
                                   std::index_sequence_for<A...>{});
            }
            static constexpr ScriptThunk get() {
                if constexpr (RetOf<R>::OK && (ArgOf<A>::OK && ...)) { return &run; }
                else { return nullptr; }
            }
        };
        template<class R, class C, class... A, R (C::*F)(A...) const> struct Thunk<F> {
            static void run(uint64_t* base) {
                const C* self = selfOf<const C>(base);
                invoke<1, R, A...>(base, [self](auto&&... a) -> decltype(auto) { return (self->*F)(static_cast<decltype(a)&&>(a)...); },
                                   std::index_sequence_for<A...>{});
            }
            static constexpr ScriptThunk get() {
                if constexpr (RetOf<R>::OK && (ArgOf<A>::OK && ...)) { return &run; }
                else { return nullptr; }
            }
        };

        /// 타입 T 의 ops(비싼 값만 — 아니면 nullptr)·표시.
        template<class T> struct TypeOf {
            static constexpr bool VALUE = std::is_copy_constructible_v<T> && std::is_copy_assignable_v<T> && std::is_destructible_v<T>;
            static constexpr bool DEFAULT = std::is_default_constructible_v<T>;
            static constexpr bool CHEAP = std::is_trivially_copyable_v<T> && std::is_trivially_default_constructible_v<T>;
            static void construct(void*, void* at) {
                if constexpr (DEFAULT) { new (at) T(); }
            }
            static void copyConstruct(void*, void* at, const void* from) {
                if constexpr (VALUE) { new (at) T(*static_cast<const T*>(from)); }
            }
            static void moveConstruct(void*, void* at, void* from) {
                if constexpr (VALUE) { new (at) T(std::move(*static_cast<T*>(from))); }
            }
            static void copyAssign(void*, void* at, const void* from) {
                if constexpr (VALUE) { *static_cast<T*>(at) = *static_cast<const T*>(from); }
            }
            static void moveAssign(void*, void* at, void* from) {
                if constexpr (VALUE) { *static_cast<T*>(at) = std::move(*static_cast<T*>(from)); }
            }
            static void destroy(void*, void* at) {
                if constexpr (std::is_destructible_v<T>) { static_cast<T*>(at)->~T(); }
            }
            static constexpr ScriptTypeOps OPS{ &construct, &copyConstruct, &moveConstruct, &copyAssign, &moveAssign, &destroy, nullptr };
            static constexpr const ScriptTypeOps* ops() { return CHEAP || !VALUE ? nullptr : &OPS; }
            static constexpr uint8_t flags(bool outside) {
                return uint8_t((VALUE ? ScriptApiType::VALUE : 0) | (DEFAULT ? ScriptApiType::DEFAULT : 0) | (outside ? ScriptApiType::OUTSIDE : 0));
            }
        };
    }
}

#endif // YR_SCRIPT_API_H_
