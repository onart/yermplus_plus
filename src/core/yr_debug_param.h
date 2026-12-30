#ifndef YR_DEBUG_PARAM_H_
#define YR_DEBUG_PARAM_H_

// Debug Parameter(spec-11 M1, 장부 M). 경로 키에 임의 타입 값을 걸어 두고 읽고 쓰는 전역 디버그 손잡이 표입니다. 빌트인 UI(M3)가 이 표를
// 트리로 비추고 고칩니다. 표는 프로그램에 하나이고 tick 스레드 전용으로 간주합니다(다른 스레드 안전장치 없음 — 사용자 Q3).
//
//   auto r  = DebugParam::get<Ranged<float>, UiSlider>("lit/ao/radius", { 0, 4, 1, 0.1f });   // r.val
//   bool on = DebugParam::get<bool, UiCheck>("lit/ao/on", true);
//   UniqueTicket t = DebugParam::set<vec4, UiColor>("lit/sun/color", vec4(1), [](const vec4& c) { ... });
//   if (DebugParam::popTrigger("lit/rebuild", -1)) { ... }
//
//   get         즉시 모드. 처음 부르면 기본값으로 등록하고 기본값을, 그 뒤로는 지금 값을 돌려줍니다(매 프레임 불러도 됨).
//   set         등록 + 값이 바뀌면 콜백(새 값). 이미 있으면 콜백만 하나 더 겁니다. 돌려받은 티켓이 사라지면 그 콜백이 풀립니다.
//               drop 되면 그 콜백은 다시 불리지 않습니다(티켓은 빈 것이 되어 지워도 무해).
//   popTrigger  즉시 모드 버튼. 처음엔 버튼으로 등록하고 false, 뒤로는 눌린 것이 쌓였으면 하나 꺼내고 true.
//   pushTrigger 이름 붙은 전역 셈 + 1(등록 안 됐으면 order 0 트리거로 만들고 셈 1).
//   drop        그 경로와 자손(성분 단위 — "a/b" 는 "a/bc" 를 지우지 않음)을 지웁니다. 묶음 우선도도 함께.
//   request     바꾸기(UI). 모아 두었다가 프레임 맨 앞(Updatee PRIORITY_DEBUG_PARAM)의 applyRequests 가 반영·콜백합니다.
//               그래서 한 프레임 안에서는 값이 바뀌지 않습니다. Ranged 는 val 만 바뀝니다.
//   lock        잠금(spec-27): UI 가 그 항목을 바꾸지 못하게(성분 enabled=false) 하고 이유 글을 그 줄 아래 보입니다. unlock 이 풂.
//   lockOption  열거형 항목의 값 하나만 잠금(드롭다운에서 그 값을 고를 수 없음, 이유는 "이름: 이유" 로 줄 아래). unlockOption 이 풂.
//               잠금은 UI 몫입니다 — 표 값·get·set·request 는 그대로입니다(코드가 잠긴 값을 넣는 것은 막지 않음). 등록된 경로만(아니면 알림).
//               다시 부르면 이유를 바꿉니다. drop 하면 잠금도 사라집니다. 이유 글은 표가 복사해 듭니다.
//
// 키: Path(M0). 빈 경로·빈 성분·'.'·'..'·절대·드라이브는 거절합니다(YR_DEBUG_ALERT 뒤 get 은 기본값, set 은 빈 티켓). 대소문자 구분.
// UI 유형: 꼬리표 H(yr_ui_hint.h)는 값 타입 T 와 짝이 맞아야 합니다(아니면 컴파일 오류):
//   UiSlider Ranged<int32_t·uint32_t·float> · UiInput int32_t·uint32_t·float·vec2·vec3·vec4 · UiCheck bool · UiDropdown 열거형
//   (yr_debug_param_enum.h 를 넣어야 함 — magic_enum) · UiText String · UiColor vec4(선형 RGBA). UiTrigger 는 popTrigger·pushTrigger 로만.
// 같은 경로를 다른 타입으로 청하면 알리고 기본값(등록 값은 그대로), 같은 타입에 UI 유형만 다르면 처음 것을 따르고 알립니다.
// Ranged 의 min·max·step 은 처음 등록한 것을 따릅니다.
// 순서(UI): 같은 부모 아래 order 가 작을수록 위, 같으면 이름(성분 바이트) 순. 묶음의 order 는 setGroupOrder 로 정한 값, 없으면 자손 중 가장
//   작은 값. order 인자의 기본 ORDER_KEEP 은 "새 항목이면 0, 있으면 그대로", 숫자를 주면 그 값으로 등록하거나 바꿉니다.
// 빌드 스위치: CMake YERM_DEBUG_PARAM(AUTO = Debug 켬·Release 끔 | ON | OFF) → YR_DEBUG_PARAM 1·0. 끄면 표가 없고 get 은 기본값,
//   set 은 빈 티켓, popTrigger 는 false, 나머지는 아무것도 하지 않습니다(이 헤더의 인라인 — 표·키 글이 바이너리에 남지 않음).

#include <climits>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "yr_function.h"
#include "yr_path.h"
#include "yr_ticket_vector.h"
#include "yr_type_id.h"
#include "yr_ui_hint.h"

#ifndef YR_DEBUG_PARAM
#   ifdef NDEBUG
#       define YR_DEBUG_PARAM 0
#   else
#       define YR_DEBUG_PARAM 1
#   endif
#endif

namespace yr {

    namespace detail {
        /// 값 타입마다의 연산(타입 지우기). 표는 이것으로 값을 만들고 고치고 지웁니다.
        struct DebugParamOps {
            size_t size;
            size_t align;
            /// dst(초기화 안 된 자리)에 src 의 깊은 복사를 만듭니다.
            void (*construct)(void* dst, const void* src);
            /// 바꾸기 반영: Ranged 는 val 만, 그 밖은 통째로 대입.
            void (*update)(void* dst, const void* src);
            void (*destroy)(void* p);
            /// 열거형만(아니면 nullptr): 값 ↔ 정수.
            int64_t (*enumGet)(const void* p);
            void (*enumSet)(void* p, int64_t v);
        };

        /// 열거형 이름 하나(yr_debug_param_enum.h 가 채움).
        struct DebugParamEnumName {
            const char* name;
            uint32_t length;
            int64_t value;
        };
        /// 열거형 이름 표. 정의는 yr_debug_param_enum.h 에만 있습니다 — 그 헤더 없이 get<E, UiDropdown> 을 부르면 불완전 타입 오류.
        template<class E> struct DebugParamEnumNames;

        /// 등록 기술(값 타입·UI 유형·연산·이름 표).
        struct DebugParamDesc {
            size_t type;
            UiHintKind kind;
            const DebugParamOps* ops;
            const DebugParamEnumName* enumNames;
            uint32_t enumCount;
        };

        template<class T> struct DebugParamIsRanged : std::false_type {};
        template<class U> struct DebugParamIsRanged<Ranged<U>> : std::true_type {};

#if YR_DEBUG_PARAM
        /// 종료 때 request 를 반영하는 Updatee 를 지웁니다(엔진이 Updator::finalize 앞에 부름). 표는 남습니다.
        void finalizeDebugParam();
#endif

        /// Debug Parameter 의 꼬리표·값 타입 짝(UiSlider 만 장 칸과 다름 — Ranged).
        template<class H, class T> struct DebugParamFits {
            static constexpr bool value = UiHintFits<H, T>::value && !std::is_same_v<H, UiTrigger> && !std::is_same_v<H, UiAngle>;
        };
        template<class T> struct DebugParamFits<UiSlider, T> {
            static constexpr bool value = std::is_same_v<T, Ranged<int32_t>> || std::is_same_v<T, Ranged<uint32_t>> || std::is_same_v<T, Ranged<float>>;
        };

        template<class T> struct DebugParamOpsOf {
            static void construct(void* d, const void* s) { new (d) T(cloneOf(*static_cast<const T*>(s))); }
            static void update(void* d, const void* s) {
                if constexpr (DebugParamIsRanged<T>::value) { static_cast<T*>(d)->val = static_cast<const T*>(s)->val; }
                else { *static_cast<T*>(d) = cloneOf(*static_cast<const T*>(s)); }
            }
            static void destroy(void* p) { static_cast<T*>(p)->~T(); }
            static int64_t enumGet(const void* p) {
                if constexpr (std::is_enum_v<T>) { return int64_t(*static_cast<const T*>(p)); }
                else { return 0; }
            }
            static void enumSet(void* p, int64_t v) {
                if constexpr (std::is_enum_v<T>) { *static_cast<T*>(p) = T(v); }
                else { (void)p; (void)v; }
            }
            static constexpr DebugParamOps OPS{ sizeof(T), alignof(T), &construct, &update, &destroy,
                                                std::is_enum_v<T> ? &enumGet : nullptr, std::is_enum_v<T> ? &enumSet : nullptr };
        };

        template<class T, class H> DebugParamDesc debugParamDesc() {
            DebugParamDesc d{ typeId<T>(), H::KIND, &DebugParamOpsOf<T>::OPS, nullptr, 0 };
            if constexpr (std::is_enum_v<T>) {
                d.enumNames = DebugParamEnumNames<T>::table(&d.enumCount);
            }
            return d;
        }
    }

    class DebugParam {
    public:
        /// order 인자의 기본: 새 항목이면 0, 있으면 있던 값 그대로.
        static constexpr int ORDER_KEEP = INT_MIN;

#if YR_DEBUG_PARAM
        template<class T, class H>
        static T get(const Path& path, const T& def, int order = ORDER_KEEP) {
            static_assert(detail::DebugParamFits<H, T>::value, "DebugParam: 이 UI 유형(꼬리표)은 이 값 타입에 쓸 수 없습니다(yr_debug_param.h 머리 주석의 짝)");
            const detail::DebugParamDesc d = detail::debugParamDesc<T, H>();
            const void* v = acquire(path, d, &def, order);
            return detail::cloneOf(v ? *static_cast<const T*>(v) : def);
        }

        template<class T, class H>
        static UniqueTicket set(const Path& path, const T& def, Function<void(const T&)> onChange, int order = ORDER_KEEP) {
            static_assert(detail::DebugParamFits<H, T>::value, "DebugParam: 이 UI 유형(꼬리표)은 이 값 타입에 쓸 수 없습니다(yr_debug_param.h 머리 주석의 짝)");
            const detail::DebugParamDesc d = detail::debugParamDesc<T, H>();
            if (!acquire(path, d, &def, order)) { return UniqueTicket(); }
            return addCallback(path, Function<void(const void*)>([f = static_cast<Function<void(const T&)>&&>(onChange)](const void* v) {
                f(*static_cast<const T*>(v));
            }));
        }

        static bool popTrigger(const Path& path, int order = ORDER_KEEP);
        static void pushTrigger(const Path& path);
        static void drop(const Path& path);
        static void setGroupOrder(const Path& group, int order);

        template<class T>
        static void request(const Path& path, const T& v) {
            requestValue(path, typeId<T>(), &detail::DebugParamOpsOf<T>::OPS, &v);
        }
        static void requestTrigger(const Path& path);
        static void applyRequests();

        static void lock(const Path& path, StringView reason);
        static void unlock(const Path& path);
        template<class E>
        static void lockOption(const Path& path, E value, StringView reason) {
            static_assert(std::is_enum_v<E>, "DebugParam::lockOption: 열거형 값만");
            lockOptionValue(path, int64_t(value), reason);
        }
        template<class E>
        static void unlockOption(const Path& path, E value) {
            static_assert(std::is_enum_v<E>, "DebugParam::unlockOption: 열거형 값만");
            unlockOptionValue(path, int64_t(value));
        }
#else
        // 끈 판: 키는 Path 로 바꾸지 않고 그대로 받아 버림(키 글이 바이너리에 남지 않게 — Q4).
        template<class T, class H, class K>
        static T get(const K&, const T& def, int = ORDER_KEEP) {
            static_assert(detail::DebugParamFits<H, T>::value, "DebugParam: 이 UI 유형(꼬리표)은 이 값 타입에 쓸 수 없습니다");
            return detail::cloneOf(def);
        }
        template<class T, class H, class K, class F>
        static UniqueTicket set(const K&, const T&, F&&, int = ORDER_KEEP) {
            static_assert(detail::DebugParamFits<H, T>::value, "DebugParam: 이 UI 유형(꼬리표)은 이 값 타입에 쓸 수 없습니다");
            return UniqueTicket();
        }
        template<class K> static bool popTrigger(const K&, int = ORDER_KEEP) { return false; }
        template<class K> static void pushTrigger(const K&) {}
        template<class K> static void drop(const K&) {}
        template<class K> static void setGroupOrder(const K&, int) {}
        template<class T, class K> static void request(const K&, const T&) {}
        template<class K> static void requestTrigger(const K&) {}
        static void applyRequests() {}
        template<class K, class R> static void lock(const K&, const R&) {}
        template<class K> static void unlock(const K&) {}
        template<class K, class E, class R> static void lockOption(const K&, E, const R&) {}
        template<class K, class E> static void unlockOption(const K&, E) {}
#endif

    private:
        friend class DebugParamView;
#if YR_DEBUG_PARAM
        /// UI 미러링(M3)이 쓰는 훑기. 부모 바로 아래 자식 하나(잎 = 그 경로에 등록된 값, 묶음 = 그 아래에 더 있음 — 둘 다면 둘로 나옴).
        struct Child {
            /// 부모 아래 성분 하나(표가 바뀔 때까지 유효).
            StringView name;
            bool group;
            /// 잎: 그 값의 order. 묶음: setGroupOrder 로 정한 값, 없으면 자손 중 가장 작은 order.
            int order;
            /// 잎만(묶음이면 nullptr): 등록 기술·지금 값·쌓인 트리거 수.
            const detail::DebugParamDesc* desc;
            const void* value;
            uint32_t triggers;
        };
        /// parent 바로 아래 자식들을 order → 이름(성분 바이트) 순으로 out 에 채웁니다(같은 이름이면 잎이 앞). parent 가 ""면 맨 위.
        static void children(const Path& parent, Array<Child>* out);
        /// 등록·drop·order 바뀜마다 하나씩 늘어남(UI 가 다시 만들지 볼 때).
        static uint64_t revision();
        /// 등록하거나 찾아 값 자리를 돌려줍니다(거절이면 알리고 nullptr). order 는 ORDER_KEEP 이거나 그 값으로 등록·바꿈.
        static const void* acquire(const Path& path, const detail::DebugParamDesc& desc, const void* def, int order);
        static UniqueTicket addCallback(const Path& path, Function<void(const void*)> fn);
        static void requestValue(const Path& path, size_t type, const detail::DebugParamOps* ops, const void* v);
        static void lockOptionValue(const Path& path, int64_t value, StringView reason);
        static void unlockOptionValue(const Path& path, int64_t value);
        /// UI 미러링이 매 프레임 묻는 잠금(spec-27). 잠겼으면 true 와 이유(표가 바뀔 때까지 유효), 아니면 false.
        static bool locked(const Path& path, StringView* reason);
        static bool optionLocked(const Path& path, int64_t value, StringView* reason);
#endif
    };

}

#endif
