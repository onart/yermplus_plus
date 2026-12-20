#ifndef YR_STAGE_H_
#define YR_STAGE_H_

// 초기화의 장(spec-12 J1) - 세계에 놓기. 내부 기록(yr_stage_record.h 의 StageRecord)을 받아 노드마다 엔티티를 만들고
// 부품(ECS 컴포넌트)을 붙이며, 장이 내려가면 자기가 만든 엔티티를 죽입니다.
//
//   StageRegistry parts;                               // 응용이 들고 로드 때 넘김(전역 아님)
//   parts.registerPart<Spin, 0, 10>("Spin", {
//       StageRegistry::field<&Spin::speed>("speed", { "spd" }),   // 옛 이름 spd 도 읽음
//       StageRegistry::field<&Spin::axis>("axis"),
//   });
//   parts.registerPart<Follow, NEVER>("Follow", { StageRegistry::field<&Follow::target>("target") });   // Entity 칸 = 노드 참조
//
//   assets.addLoader<StageRecord>();
//   Stage level;
//   level.loadSync(assets, "stages/level1.yrstage", parts);     // 시험·툴용 동기 길. load 는 프레임 맨 앞에 놓음
//   Entity lamp = level.find(StageKey("lamp"));
//   ScopedEntity keep = level.detach(StageKey("door1"));        // 장이 내려가도 살아남음
//
// 놓기는 두 단계입니다(축 8).
//   ① 노드 순(파일의 전위 순, 품은 노드는 품은 노드 바로 뒤)으로 엔티티를 만들고, 노드 안 부품 순으로 컴포넌트를 붙여 칸 값을 채웁니다.
//      같은 노드에 같은 부품이 여러 번 적히면(코드 빌더로 덧붙인 것 등) 컴포넌트 하나에 차례로 덮어씁니다.
//      노드 참조 칸은 모두 놓은 뒤 풉니다. 시트 열쇠가 비면("@") 넘어가고(칸 그대로, 알림 없음), 풀 열쇠가 하나도 없으면 풀기를
//      통째로 건너뜁니다.
//   ② 준비 훅 T::onReady(const Entity&) 이 있으면 노드 순 → 부품 순으로 부릅니다. 훅끼리 서로의 결과에 기대지 마십시오
//      (순서는 파일이 정하고, 같은 장 안의 다른 훅이 이미 돌았는지는 보장하지 않는 것으로 씁니다).
// update 는 등록 때 정한 Manager(period·priority·reap)가 돌립니다. 장이 따로 돌리지 않습니다.
//
// 오류는 둘로 나뉩니다.
//   로드 오류   열쇠 중복·해시 충돌·품기 순환·품은 기록 없음. 아무것도 남기지 않고 FAILED 가 됩니다(반쯤 놓인 장 없음).
//   칸 오류     모르는 부품·칸, 값 형식 불일치, 못 찾은 참조, 덮어쓰기 대상 없음, 런타임 값과 시트 열쇠 겹침(YR_STAGE_REF_CHECK).
//               YR_DEBUG_ALERT 를 내고 그 칸(부품)만 버리고 계속합니다. failures()·lastReason() 으로 셉니다.
//
// 스레드: 전부 tick 스레드 전용입니다(ECS 와 같음). 등록표는 장이 놓이는 동안(비동기 load 면 다 놓일 때까지) 살아 있어야 합니다.

#include <cstdint>
#include "yr_function.h"
#include <initializer_list>
#include "yr_unique_ptr.h"
#include <type_traits>
#include "yr_array.h"
#include "yr_hash_map.h"
#include "yr_string.h"

#include "yr_stage_record.h"
#include "yr_tmp.h"
#include "yr_ui_hint.h"
#include "yr_type_id.h"

/// 노드 참조 칸에 런타임 값(기본 생성자·코드 빌더가 넣은 엔티티)이 있는데 시트도 열쇠를 적었을 때의 판정(축 8).
/// 켜면 YR_DEBUG_ALERT + 실패 수 + 런타임 값 유지, 끄면 판정 코드가 없고 시트 열쇠로 덮어씁니다. 기본은 Debug 켬·Release 끔.
#ifndef YR_STAGE_REF_CHECK
#   ifdef NDEBUG
#       define YR_STAGE_REF_CHECK 0
#   else
#       define YR_STAGE_REF_CHECK 1
#   endif
#endif

namespace yr {

    namespace tmp {
        YR_DECLARE_MEM_SIG_CHECKER(onReady);
    }

    /// 칸 형식. 멤버 타입에서 정해집니다.
    enum class StageFieldType : uint8_t {
        BOOL,       // bool
        INT32,      // int32_t
        UINT32,     // uint32_t
        FLOAT,      // float
        VEC2,       // vec2
        VEC3,       // vec3
        VEC4,       // vec4 (색은 선형 RGBA)
        QUAT,       // quat (파일 순서 x y z w)
        STRING,     // String
        ENUM,       // 열거형. 파일에는 이름
        NODE_REF,   // Entity. 파일에는 "@열쇠"
        ASSET,      // AssetRef<T>. 파일에는 애셋 경로(빈 글자면 칸 그대로). 장이 놓기 전에 주문해 다 준비된 뒤 놓음(축 3)
        FLOAT_ARRAY,  // Array<float>. 파일에는 [a, b, …] (spec-53 J2D-2, StageValue::Kind::LIST)
        VEC2_ARRAY,   // Array<vec2>. 파일에는 [[x, y], …]
        VEC4_ARRAY,   // Array<vec4>. 파일에는 [[x, y, z, w], …]
        VEC3_ARRAY,   // Array<vec3>. 파일에는 [[x, y, z], …] (spec-59 PJ2 — 볼록 껍질 점)
    };

    /// 애셋 칸의 값(타입을 지운 강한 참조). 장이 주문 결과를 놓을 때까지 들고, 칸에 넣을 때 건넵니다.
    /// type 은 든 것의 typeId(AssetRef<T> 면 typeId<T>(), 등록표 맥락이 만든 기본 도형 등은 그 맥락이 정한 것).
    struct StageAssetHold {
        size_t type = 0;
        virtual ~StageAssetHold() = default;
    };
    /// AssetRef<T> 를 든 값.
    template<class T> struct StageAssetRef final : StageAssetHold {
        AssetRef<T> ref;
    };
    /// 애셋 칸 주문의 끝 알림. 성공이면 hold 가 차 있습니다.
    using StageAssetDone = Function<void(UniquePtr<StageAssetHold> hold, AssetLoadResult result, uint32_t detail)>;
    /// T 의 애셋 칸 주문(StageFieldDesc::assetLoad 자리). 성공하면 StageAssetRef<T> 를 넘깁니다.
    template<class T> struct StageAssetOrder {
        static AssetOrder load(AssetManager& assets, const char* path, StageAssetDone done) {
            return assets.load<T>(path, [done = std::move(done)](AssetRef<T> r, AssetLoadResult result, uint32_t detail) {
                UniquePtr<StageAssetHold> hold;
                if (result == AssetLoadResult::OK && r.get()) {
                    auto h = makeUnique<StageAssetRef<T>>();
                    h->type = typeId<T>();
                    h->ref = std::move(r);
                    hold = std::move(h);
                }
                done(std::move(hold), result, detail);
            });
        }
    };

    /// 애셋 칸이 받아진 뒤 더 받아야 할 애셋 하나(모델 → 메시·머티리얼, StageFieldDesc::assetMore).
    struct StageAssetNeed {
        size_t type = 0;
        String path;
        AssetOrder (*load)(AssetManager& assets, const char* path, StageAssetDone done) = nullptr;
    };

    /// 펼치기 훅이 적는 아이 노드 하나(StageRegistry::Part::expand). 장이 엔티티·노드를 만듭니다.
    struct StageExpandNode {
        /// 열쇠 이름. 장 노드 열쇠는 "펼친 노드 경로/name". 비거나 같은 펼치기 안에서 겹치면 열쇠 없이 놓습니다(알림 + 실패 수).
        String name;
        /// 이 펼치기 목록 안 부모 번호(앞 것), -1 이면 펼친 노드.
        int32_t parent = -1;
    };

    /// enum 칸의 이름–값 하나.
    struct StageEnumName {
        const char* name;
        int64_t value;
    };

    /// 칸 하나의 기술.
    struct StageFieldDesc {
        DeepCopyString name;
        /// 판이 오르며 바뀐 옛 이름. 읽을 때 지금 이름으로 옮깁니다.
        DeepCopyArray<DeepCopyString> oldNames;
        StageFieldType type = StageFieldType::BOOL;
        /// ENUM 의 밑 타입 크기(1·2·4·8)와 부호.
        uint8_t enumBytes = 0;
        bool enumSigned = false;
        DeepCopyArray<StageEnumName> enumNames;
        /// 부품 객체 → 칸 주소. nullptr 이면 byOffset 칸이거나 접근자 칸(set·get)입니다.
        void* (*address)(void* part) = nullptr;
        /// 칸 자리가 런타임 값인 주소 칸(해석 부품, spec-51 JR5): 칸 주소 = 부품 객체 + offset. address 와 함께 쓰지 않습니다.
        bool byOffset = false;
        uint32_t offset = 0;
        /// 칸이 부품 객체 안의 멤버인지(address 또는 byOffset — 아니면 접근자 칸).
        bool direct() const { return address != nullptr || byOffset; }
        /// direct() 인 칸의 주소.
        void* memberOf(void* part) const { return address ? address(part) : static_cast<char*>(part) + offset; }
        /// 접근자 칸(빌트인처럼 setter 를 거쳐야 하는 칸). value 는 칸 형식의 값 하나를 가리킵니다:
        /// bool·int32_t·uint32_t·float·float[2~4](vec·quat)·String·int64_t(ENUM)·Entity·const StageAssetHold*(ASSET)·
        /// Array<float>·Array<vec2>·Array<vec3>·Array<vec4>(배열 칸).
        /// set 이 false 면 값이 맞지 않는 것으로 셉니다(BAD_VALUE). get 은 쓰기(write)가 읽습니다(ASSET 은 부르지 않음).
        bool (*set)(void* part, const void* value) = nullptr;
        void (*get)(const void* part, void* value) = nullptr;
        /// ASSET: 든 것의 typeId 와 주문 함수(같은 (typeId, 경로)는 장 안에서 한 번만 주문).
        size_t assetType = 0;
        AssetOrder (*assetLoad)(AssetManager& assets, const char* path, StageAssetDone done) = nullptr;
        /// ASSET 이고 주소 칸이면 멤버에 넣는 함수.
        void (*assetAssign)(void* member, const StageAssetHold* hold) = nullptr;
        /// ASSET: 관리자에 주문하지 않고 등록표 맥락이 직접 만드는 경로(기본 도형 "yr:…" 등). 그 경로면 true 를 돌려주고 out 에
        /// 결과(실패면 비움)와 result·detail 을 넣습니다. 아니면 false. nullptr 이면 모든 경로를 주문합니다.
        bool (*assetLocal)(void* context, const String& path, UniquePtr<StageAssetHold>* out, AssetLoadResult* result,
                           uint32_t* detail) = nullptr;
        /// ASSET: 받은 hold 가 더 받아야 할 것을 out 에 적습니다(있으면). 장이 그것들을 주문하고 끝날 때마다 assetJoin(hold, 번호, 받은 것)
        /// 으로 넣습니다. 모두 받을 때까지 놓지 않고, 하나라도 못 받으면 이 칸의 애셋이 실패입니다(그 부품만 붙이지 않음).
        /// 관리자가 없는 길(place)에서는 더 받을 것이 있으면 실패입니다.
        void (*assetMore)(const StageAssetHold* hold, Array<StageAssetNeed>* out) = nullptr;
        void (*assetJoin)(StageAssetHold* hold, size_t index, const StageAssetHold* more) = nullptr;
        /// 편집 UI 힌트(yr_ui_hint.h). 꼬리표를 준 field·enumField·property·enumProperty 가 채웁니다.
        UiHint hint;
        /// 놓을 때만 듣는 칸(마무리 훅이 쓰거나, 씬에 등록된 동안 바꿀 수 없는 것). 켜면 편집 API setField 가 애셋 칸처럼 그 노드를 빼고
        /// 새 값으로 다시 놓습니다(품은·펼친 노드는 다시 놓을 수 없어 실패). 불러오기·놓기에는 뜻이 없습니다.
        bool reinsertOnEdit = false;
    };

    namespace detail {
        template<class M> struct StageMemberOf;
        template<class C, class U> struct StageMemberOf<U C::*> {
            using Class = C;
            using Type = U;
        };

        /// 멤버 타입 → 칸 형식(enum·AssetRef 밖).
        template<class U> struct StageFieldTypeOf {
            static constexpr bool VALID = std::is_same_v<U, bool> || std::is_same_v<U, int32_t> || std::is_same_v<U, uint32_t> ||
                                          std::is_same_v<U, float> || std::is_same_v<U, vec2> || std::is_same_v<U, vec3> ||
                                          std::is_same_v<U, vec4> || std::is_same_v<U, quat> || std::is_same_v<U, String> ||
                                          std::is_same_v<U, Entity> || std::is_same_v<U, Array<float>> ||
                                          std::is_same_v<U, Array<vec2>> || std::is_same_v<U, Array<vec3>> || std::is_same_v<U, Array<vec4>>;
            static constexpr StageFieldType VALUE =
                std::is_same_v<U, bool> ? StageFieldType::BOOL : std::is_same_v<U, int32_t> ? StageFieldType::INT32 :
                std::is_same_v<U, uint32_t> ? StageFieldType::UINT32 : std::is_same_v<U, float> ? StageFieldType::FLOAT :
                std::is_same_v<U, vec2> ? StageFieldType::VEC2 : std::is_same_v<U, vec3> ? StageFieldType::VEC3 :
                std::is_same_v<U, vec4> ? StageFieldType::VEC4 : std::is_same_v<U, quat> ? StageFieldType::QUAT :
                std::is_same_v<U, String> ? StageFieldType::STRING : std::is_same_v<U, Array<float>> ? StageFieldType::FLOAT_ARRAY :
                std::is_same_v<U, Array<vec2>> ? StageFieldType::VEC2_ARRAY : std::is_same_v<U, Array<vec3>> ? StageFieldType::VEC3_ARRAY :
                std::is_same_v<U, Array<vec4>> ? StageFieldType::VEC4_ARRAY :
                StageFieldType::NODE_REF;
        };

        /// AssetRef<T> 인지.
        template<class U> struct StageAssetRefOf { static constexpr bool VALUE = false; };
        template<class T> struct StageAssetRefOf<SharedPtr<T, true>> {
            static constexpr bool VALUE = true;
            using Type = T;
        };

        /// 접근자 함수의 꼴 bool(C&, const U&)·U(const C&).
        template<class F> struct StageSetterOf;
        template<class C, class U> struct StageSetterOf<bool (*)(C&, const U&)> {
            using Class = C;
            using Type = U;
        };
    }

    /// 사용자 부품 등록표.
    class StageRegistry {
    public:
        /// 등록된 부품 하나.
        struct Part {
            String name;
            /// typeId<T>().
            size_t typeId = 0;
            Array<StageFieldDesc> fields;
            /// 스크립트 부품(spec-37 JIa)의 배치 해시(생성 struct 의 YRS_LAYOUT_HASH — 선언의 칸 이름·타입·순서에서 셈, 플랫폼과 무관).
            /// C++ 로 손으로 등록한 부품은 0 입니다. 등록표는 적어 두기만 하고 비교하지 않습니다(단위 경계 검사는 JIb).
            uint64_t layoutHash = 0;
            /// 등록한 쪽의 맥락(빌트인은 StageSceneContext). add·finish·칸의 assetLocal 에 건넵니다. 사용자 부품은 nullptr.
            void* context = nullptr;
            /// 엔티티에 붙이고(있으면 그것) 객체 주소를 돌려줌. 다음 dense 변경 전까지 유효합니다.
            void* (*add)(void* context, const Entity& e) = nullptr;
            /// 붙어 있으면 객체 주소, 없으면 nullptr.
            void* (*get)(void* context, const Entity& e) = nullptr;
            /// 떼기(있으면). 해석 런타임(spec-51)이 저장 꼴을 모른 채 부품에 닿는 길(add·get·remove·each)입니다. 없으면 그 길로 못 뗌.
            void (*remove)(void* context, const Entity& e) = nullptr;
            /// 붙어 있는 것마다 fn(user, 객체 주소, 엔티티)(있으면). 도는 동안 원소를 옮기지 않습니다(Manager::each). 없으면 그 길로 못 훑음.
            void (*each)(void* context, void (*fn)(void* user, void* part, const Entity& e), void* user) = nullptr;
            /// 노드의 부품을 다 붙이고 칸을 채운 뒤 부품 순으로 부름(있으면). parent 는 노드의 부모 엔티티(없으면 빈 핸들).
            /// false 면 칸 오류로 셉니다(BAD_VALUE). 빌트인이 Transform 잇기·씬 등록에 씁니다. 참조 풀기·준비 훅보다 먼저입니다.
            bool (*finish)(void* context, void* part, const Entity& e, const Entity& parent) = nullptr;
            /// 노드를 아이 노드들로 펼칩니다(있으면, 모델 펼치기). 장의 모든 노드를 놓고 마무리 훅을 부른 뒤, 노드 참조 풀기 전에
            /// 노드 순 → 부품 순으로 부릅니다. 아이를 out 에 적고 돌려준 값이 false 면 칸 오류(BAD_VALUE)이고 아무것도 펼치지 않습니다.
            /// 장은 아이마다 엔티티·노드를 만들어(열쇠는 StageExpandNode 참고) 차례로 expandBuild(번호, 아이, 아이의 부모 엔티티)를
            /// 부릅니다(false 면 칸 오류). 펼친 노드는 find·parent·detach 에 들고, write 는 쓰지 않습니다(펼친 부품의 칸만으로 다시 만듦).
            bool (*expand)(void* context, void* part, const Entity& e, Array<StageExpandNode>* out) = nullptr;
            /// part 는 부를 때마다 다시 찾은 펼친 노드의 부품입니다(앞 부름이 같은 컴포넌트를 아이에 붙여 dense 가 움직일 수 있음).
            bool (*expandBuild)(void* context, void* part, size_t index, const Entity& child, const Entity& parent) = nullptr;
            /// onReady 가 있으면 그것을 부름(context 는 위 context). 없으면 nullptr.
            void (*ready)(void* context, void* part, const Entity& e) = nullptr;
        };

        /// 칸 기술. M 은 멤버 포인터(&T::x)입니다. 멤버 타입이 칸 형식을 정합니다(enum 은 enumField, AssetRef<T> 는 애셋 칸).
        template<auto M> static StageFieldDesc field(const char* name, std::initializer_list<const char*> oldNames = {});
        /// enum 칸 기술. names 가 파일에 적히는 이름–값 표입니다.
        template<auto M> static StageFieldDesc enumField(const char* name, std::initializer_list<StageEnumName> names,
                                                         std::initializer_list<const char*> oldNames = {});
        /// 접근자 칸 기술. Set 은 bool(C&, const U&), Get 은 U(const C&) 인 함수입니다(U 는 field 의 멤버 타입과 같은 것들).
        template<auto Set, auto Get> static StageFieldDesc property(const char* name, std::initializer_list<const char*> oldNames = {});
        /// enum 접근자 칸 기술.
        template<auto Set, auto Get> static StageFieldDesc enumProperty(const char* name, std::initializer_list<StageEnumName> names,
                                                                         std::initializer_list<const char*> oldNames = {});
        /// 위 넷에 UI 힌트를 붙인 꼴(field<&Spin::speed, UiSlider>("speed", { 0, 10, 0.1f })). 꼬리표 H 가 멤버 타입에 맞지 않으면
        /// 컴파일 오류입니다(UiHintFits).
        template<auto M, class H, class = decltype(H::KIND)> static StageFieldDesc field(const char* name, const H& hint, std::initializer_list<const char*> oldNames = {});
        template<auto M, class H, class = decltype(H::KIND)> static StageFieldDesc enumField(const char* name, std::initializer_list<StageEnumName> names, const H& hint,
                                                                  std::initializer_list<const char*> oldNames = {});
        template<auto Set, auto Get, class H, class = decltype(H::KIND)> static StageFieldDesc property(const char* name, const H& hint,
                                                                             std::initializer_list<const char*> oldNames = {});
        template<auto Set, auto Get, class H, class = decltype(H::KIND)> static StageFieldDesc enumProperty(const char* name, std::initializer_list<StageEnumName> names,
                                                                                 const H& hint, std::initializer_list<const char*> oldNames = {});

        /// 중첩 멤버 칸 기술(spec-37 JIa — struct 칸을 끝 칸으로 펼침). 멤버 포인터 사슬 &Bob::pos, &Range::lo 의 끝 멤버가 칸이고,
        /// 이름은 부르는 쪽이 정합니다(생성기는 "pos.lo"). 끝 멤버 타입은 field 와 같은 것들(애셋 칸 빼고, enum 은 nestedEnumField)입니다.
        /// 힌트는 값으로 줍니다(nestedField<&Bob::pos, &Range::lo>("pos.lo", UiSlider{ 0, 10, 0.1f })).
        template<auto M0, auto M1, auto... Ms> static StageFieldDesc nestedField(const char* name, std::initializer_list<const char*> oldNames = {});
        template<auto M0, auto M1, auto... Ms, class H, class = decltype(H::KIND)>
        static StageFieldDesc nestedField(const char* name, const H& hint, std::initializer_list<const char*> oldNames = {});
        /// 중첩 enum 멤버 칸 기술.
        template<auto M0, auto M1, auto... Ms> static StageFieldDesc nestedEnumField(const char* name, std::initializer_list<StageEnumName> names,
                                                                                     std::initializer_list<const char*> oldNames = {});
        template<auto M0, auto M1, auto... Ms, class H, class = decltype(H::KIND)>
        static StageFieldDesc nestedEnumField(const char* name, std::initializer_list<StageEnumName> names, const H& hint,
                                              std::initializer_list<const char*> oldNames = {});

        /// 부품을 등록합니다. 이름·타입이 이미 있거나 칸 이름(옛 이름 포함)이 겹치거나 "type"·"node" 면 알리고 false.
        /// layoutHash 는 스크립트 부품의 배치 해시(Part::layoutHash)이고, 손 등록은 0 그대로 둡니다.
        template<class T, uint32_t periodMS = 0, int priority = 0, Reap reap = Reap::MarkCompact>
        bool registerPart(const char* name, std::initializer_list<StageFieldDesc> fields, uint64_t layoutHash = 0);
        /// 다 채운 기술로 등록합니다(빌트인·맥락이 있는 부품). 검사는 위와 같습니다. add·get 이 있어야 합니다.
        bool registerPart(Part&& part);
        /// 등록한 이름 part.name 의 기술을 그 자리에서 바꿉니다(해석 단위 리로드, spec-51 JR5b). Part 객체 주소가 그대로라 놓인 장이 든
        /// 기술 포인터가 새 기술을 봄. 검사는 registerPart 와 같고(typeId 는 자기 것만 겹쳐도 됨), 없는 이름이면 알리고 false.
        /// 장을 놓거나 편집하는 중에 부르지 마십시오(칸 기술 포인터가 바뀜).
        bool replacePart(Part&& part);

        /// 편집 표식(spec-17 축 6-3). 툴이 게임 등록 함수를 부르기 전에 켭니다. 켜진 동안 등록하는 템플릿 registerPart<T, …> 는
        /// 주기를 NEVER 로 붙이고(add·get 이 같이 바뀌어 툴 안에서는 어긋나지 않음 — update 가 돌지 않음) onReady 를 부르지 않습니다.
        /// 빌트인(Part&& 길)은 그대로입니다. 이미 등록한 부품은 바뀌지 않습니다.
        void setEditing(bool on) { editing_ = on; }
        bool editing() const { return editing_; }

        /// 이름으로 찾습니다. 없으면 nullptr.
        const Part* find(StringView name) const;
        /// 타입으로 찾습니다. 없으면 nullptr.
        template<class T> const Part* find() const { return findType(typeId<T>()); }
        /// 등록 순으로 훑기.
        size_t partCount() const { return parts.size(); }
        const Part* partAt(size_t i) const { return i < parts.size() ? parts[i].get() : nullptr; }

    private:
        const Part* findType(size_t id) const;

        Array<UniquePtr<Part>> parts;
        HashMap<String, size_t> byName;
        bool editing_ = false;
    };

    /// 편집 API(spec-17 T2)의 참조 한 줄: 노드 참조 칸 하나(source 노드의 part.field)가 가리키던 것. 노드는 (scope, id) 로
    /// 가리키고(Stage::NodeView), 대상이 번호 없는 노드면 entity 를 그대로 듭니다. 다시 놓은 뒤 insert 가 다시 잇습니다.
    struct StageLink {
        uint64_t sourceScope = 0;
        uint64_t sourceId = 0;
        String part;
        String field;
        uint64_t targetScope = 0;
        uint64_t targetId = 0;
        Entity entity{ nullptr };
    };

    /// 뺀 갈래(Stage::remove). fragment 는 그 갈래 하나를 뿌리로 쓴 온전한 장 파일({"stage":1,"nodes":[…]})이고, links 는 갈래
    /// 안의 참조 칸과 바깥에서 갈래를 가리키던 참조 칸입니다(되살릴 때 insert 에 넘김).
    struct StageCut {
        String fragment;
        Array<StageLink> links;
    };

    /// 초기화의 장. 노드마다 ScopedEntity 를 들고, 소멸하거나 unload 하면 놓습니다(엔티티가 죽음).
    /// 장 여럿을 따로 로드·내림합니다. "현재 장" 전역은 없고, 열쇠는 장 안에서만 풉니다(축 4).
    ///
    /// 편집 API(spec-17 T2, 툴용): 놓인 장을 그 자리에서 고칩니다. 노드는 칸 번호(0 ~ nodeSlots())로 가리키고, 구조를 바꾸면
    /// 번호가 바뀌므로 명령은 변하지 않는 노드 번호(id, findId)로 들고 부를 때마다 칸 번호를 찾습니다.
    ///   - 고칠 수 있는 노드는 맨 위 기록의 노드(품은 장의 안쪽·펼친 노드가 아님, 떼어 가지 않음)입니다. 안쪽·펼친 노드는 읽기만.
    ///   - 부모 바꾸기·부품 더하기/빼기·애셋 칸 바꾸기는 그 갈래를 빼고(remove) 조각으로 다시 놓습니다(insert). 엔티티는 새로 생기고,
    ///     갈래 안팎의 참조 칸은 StageLink 로 다시 잇습니다. Transform 은 지역 값 그대로입니다(부모를 바꾸면 월드 자리가 바뀜).
    ///   - 칸 오류·로드 오류는 놓기와 같이 failures()·lastReason() 으로 셉니다(부를 때마다 0 부터).
    class Stage {
    public:
        static constexpr uint32_t NONE = 0xFFFFFFFFu;

        /// 노드 칸 하나를 읽은 것(nodeView). 문자열 보기는 다음 구조 변경 전까지 유효합니다.
        struct NodeView {
            /// 떼어 갔으면 빈 핸들.
            Entity entity{ nullptr };
            StringView key;
            /// 장 안 전체 경로(품은 노드는 "품은/안쪽", 열쇠 없는 노드가 품은 것은 '#' 로 시작).
            StringView path;
            StringView embed;
            /// 변하지 않는 노드 번호(0 = 없음)와 그 범위(맨 위 기록의 노드는 0, 품은 장의 안쪽 노드는 품은 노드 사슬의 번호).
            uint64_t id = 0;
            uint64_t scope = 0;
            /// 부모 칸 번호, 품은 맨 위 노드 칸 번호(맨 위 기록의 노드면 NONE).
            uint32_t parent = NONE;
            uint32_t embedRoot = NONE;
            /// 펼치기로 만든 노드.
            bool expanded = false;
            /// 장이 붙인 부품(놓은 순).
            uint32_t partCount = 0;
            const StageRegistry::Part* const* parts = nullptr;
            const StageRegistry::Part* part(uint32_t k) const { return k < partCount ? parts[k] : nullptr; }
            /// 고칠 수 있는 노드인지(맨 위 기록, 펼치지 않음, 떼어 가지 않음).
            bool editable() const { return embedRoot == NONE && !expanded && !detail::EntityInternal::isEmpty(entity); }
        };
        enum class State : uint8_t {
            /// 아무것도 놓지 않음.
            EMPTY,
            /// 장 파일을 기다림(load).
            LOADING,
            /// 다 놓음(칸 오류가 있어도 READY).
            READY,
            /// 장 파일을 못 읽었거나 로드 오류. 아무것도 남지 않음.
            FAILED,
            /// unload 함.
            UNLOADED,
        };

        enum class Reason : uint32_t {
            NONE,
            /// 장 파일 애셋 실패(loadResult·loadDetail).
            LOAD,
            /// 품기가 돌고 돎(로드 오류).
            CYCLE,
            /// 품은 기록이 이어져 있지 않음(로드 오류). 관리자 없이 해석한 기록을 바로 놓을 때 등.
            EMBED_MISSING,
            /// 같은 경로의 열쇠가 둘(로드 오류).
            DUPLICATE_KEY,
            /// 다른 경로인데 해시가 같음(로드 오류).
            KEY_COLLISION,
            /// 등록되지 않은 부품(그 부품만 버림).
            UNKNOWN_PART,
            /// 부품에 없는 칸(그 칸만 버림).
            UNKNOWN_FIELD,
            /// 값이 칸 형식과 맞지 않음(그 칸만 버림).
            BAD_VALUE,
            /// 참조 열쇠를 장 안에서 못 찾음(칸 그대로).
            REF_NOT_FOUND,
            /// 런타임 값이 있는 칸에 시트도 열쇠를 적음(런타임 값 유지).
            REF_CONFLICT,
            /// 덮어쓰기 대상(노드·부품)이 없음.
            OVERRIDE_TARGET,
            /// 이미 놓였거나 로드 중인데 다시 놓으려 함.
            BUSY,
            /// 애셋 칸의 애셋을 못 얻음(그 부품만 붙이지 않음). 결과는 loadResult·loadDetail(마지막 실패 애셋의 것).
            ASSET_FAILED,
            /// 펼친 노드의 이름이 비었거나 겹침(그 노드는 열쇠 없이 놓음).
            EXPAND_KEY,
            /// 편집 API 를 맞지 않게 부름(없는·고칠 수 없는 노드, 자기 갈래 밑으로 옮기기, 틀린 열쇠, 없는 부품·칸, 조각 해석 실패 등).
            EDIT,
        };

        /// 진단용 수치.
        struct Stats {
            uint32_t nodes = 0;
            uint32_t parts = 0;
            uint32_t refsResolved = 0;
            /// 노드 참조 풀기 단계를 돈 횟수(열쇠가 하나도 없으면 0).
            uint32_t resolvePasses = 0;
            uint32_t readyCalls = 0;
            /// 애셋 칸의 서로 다른 (형식, 경로) 수와 그중 관리자에 주문한 수(나머지는 맥락이 직접 만든 것).
            uint32_t assets = 0;
            uint32_t assetOrders = 0;
            /// 애셋 실패로 붙이지 않은 부품 수.
            uint32_t partsDropped = 0;
            /// 펼치기로 만든 노드 수(nodes 에 듦).
            uint32_t expanded = 0;
        };

        Stage() = default;
        ~Stage();
        Stage(const Stage&) = delete;
        Stage& operator=(const Stage&) = delete;

        /// 장 파일을 읽어 그 자리에서 놓습니다(시험·툴용). 관리자에 StageRecord 로더가 있어야 합니다. 애셋 칸의 애셋도 그 자리에서
        /// 기다립니다. READY 면 true.
        bool loadSync(AssetManager& assets, const char* path, const StageRegistry& registry);
        /// 장 파일을 주문하고, 그것과 애셋 칸이 가리키는 애셋이 모두 끝나면 관리자의 프레임 맨 앞(또는 wait 자리)에서 한 번에 놓습니다
        /// (그때까지 LOADING, 반쯤 놓인 장 없음). 장 파일의 주문 번호(이미 바쁘면 0).
        AssetOrder load(AssetManager& assets, const char* path, const StageRegistry& registry);
        /// 기록을 바로 놓습니다(코드 빌더 길). 애셋 칸은 맥락이 직접 만드는 경로(assetLocal)만 되고, 그 밖의 경로는 관리자가 없어
        /// 실패(ASSET_FAILED, loadResult NO_LOADER)로 셉니다. READY 면 true.
        bool place(const StageRecord& record, const StageRegistry& registry);
        /// 노드를 다 놓습니다(엔티티가 죽음). 로드 중이면 장 파일·애셋 주문을 취소합니다.
        void unload();

        State state() const { return state_; }
        /// 마지막 칸 오류·로드 오류의 원인.
        Reason lastReason() const { return reason_; }
        /// Reason 의 이름("UNKNOWN_FIELD" 등 — 툴의 실패 까닭 글).
        static const char* reasonName(Reason r);
        /// 칸 오류 수(로드 오류는 세지 않음).
        uint32_t failures() const { return failures_; }
        /// 장 파일 애셋의 결과(Reason::LOAD 일 때).
        AssetLoadResult loadResult() const { return loadResult_; }
        uint32_t loadDetail() const { return loadDetail_; }
        const Stats& stats() const { return stats_; }

        /// 열쇠로 노드 엔티티를 찾습니다. 없거나 떼어 갔으면 빈 핸들.
        Entity find(StageKey key) const;
        /// 노드의 부모(중첩 children 의 부모, 품은 노드의 뿌리면 품은 노드) 엔티티. 뿌리·없음이면 빈 핸들.
        Entity parent(StageKey key) const;
        /// 노드의 ScopedEntity 를 꺼내 넘깁니다. 장은 그 노드를 잊습니다(find·write 에서 빠짐). 없으면 빈 것.
        ScopedEntity detach(StageKey key);
        /// 장이 든 노드 수(떼어 간 것 제외).
        size_t nodeCount() const;

        /// 살아 있는 장을 텍스트로 씁니다(툴 저장). 부품의 지금 칸 값을 등록된 칸으로 읽습니다.
        /// 품은 노드는 embed 경로 + 열쇠 있는 안쪽 노드의 모든 칸을 override 로 씁니다. 참조는 장 안 노드면 "@경로", 아니면 "@".
        /// 노드마다 장이 붙인 부품을 먼저, 그 뒤에 런타임에 붙은(등록표에 있는) 부품을 등록 순으로 씁니다.
        /// 애셋 칸은 놓을 때의 경로를 씁니다(런타임에 붙은 부품·바꾼 애셋은 알 수 없어 빈 글자).
        /// node 를 주면 그 갈래 하나를 뿌리로 한 조각을 씁니다(편집 API 의 remove·되살리기용, 고칠 수 있는 노드만 — 아니면 빈 글자).
        /// 번호(id)가 있는 맨 위 기록의 노드는 "id" 도 씁니다.
        String write(const StageRegistry& registry, uint32_t node = NONE) const;

        // ---- 편집 API(spec-17 T2) ----
        /// 노드 칸 수(떼어 간 것 포함).
        uint32_t nodeSlots() const { return uint32_t(nodes.size()); }
        /// 칸 하나를 읽습니다. 범위 밖이면 빈 것.
        NodeView nodeView(uint32_t node) const;
        /// (scope, id) 인 노드 칸 번호(떼어 간 것 제외). id 0 이나 없으면 NONE.
        uint32_t findId(uint64_t scope, uint64_t id) const;
        /// 노드 번호를 매깁니다(툴이 열 때·새 노드). 장 안 겹침은 부르는 쪽이 봅니다. 범위 밖이면 false.
        bool setNodeId(uint32_t node, uint64_t id);
        /// 기록(조각)을 parent(NONE = 맨 위)의 position 번째 아이(맨 위 기록의 아이 차례, 넘으면 끝)로 놓습니다. 품기는 이어져 있어야 합니다.
        /// 애셋 칸은 assets 가 있으면 그 자리에서 기다려 받습니다. links 가 있으면 놓은 뒤 다시 잇습니다. 비었거나(EMPTY·UNLOADED·FAILED)
        /// 놓인 장에서 됩니다. 놓은 첫 뿌리의 칸 번호, 로드 오류(열쇠 겹침 등)면 아무것도 남기지 않고 NONE.
        uint32_t insert(uint32_t parent, uint32_t position, const StageRecord& fragment, const StageRegistry& registry, AssetManager* assets,
                        const Array<StageLink>* links = nullptr);
        /// 고칠 수 있는 노드의 갈래를 뺍니다(엔티티가 죽음). out 에 조각·참조를 씁니다. bound 를 주면 조각을 해석해 품기까지 이은 기록도
        /// 씁니다(다시 놓기용). 성공하면 true.
        bool remove(uint32_t node, const StageRegistry& registry, StageCut* out, StageRecord* bound = nullptr);
        /// 노드를 parent(NONE = 맨 위)의 position 번째 아이로 옮깁니다(position 은 옮긴 노드를 뺀 아이 차례). 부모가 같으면 차례만 바꾸고
        /// (엔티티 그대로), 다르면 다시 놓습니다. 옮긴 노드의 새 칸 번호, 실패면 NONE.
        uint32_t move(uint32_t node, uint32_t parent, uint32_t position, const StageRegistry& registry, AssetManager* assets);
        /// 노드의 부품(이름) 칸(이름)에 값을 넣습니다(칸 기술의 set·주소 그대로, 형식 맞추기는 놓기와 같음). 노드 참조는 REF(장 안 경로,
        /// 빈 것 = 빈 참조) 또는 ENTITY. 애셋 칸(STRING 경로)은 그 노드를 다시 놓습니다(고칠 수 있는 노드만 — 칸 번호가 바뀔 수 있어
        /// 명령은 id 로 다시 찾음). 성공하면 true.
        bool setField(uint32_t node, StringView part, StringView field, const StageValue& value, const StageRegistry& registry,
                      AssetManager* assets);
        /// 노드의 부품 칸의 지금 값. 수·불·글자(enum 은 이름)·REF(경로, entity 도 채움 — 장 밖이거나 열쇠 없는 대상이면 text 빔)·
        /// 애셋 칸은 놓을 때의 경로(STRING). 없으면 false.
        bool getField(uint32_t node, StringView part, StringView field, StageValue* out) const;
        /// 노드에 부품을 더하거나(칸은 기본값) 뺍니다. 그 노드를 다시 놓습니다. 다시 놓은 노드의 칸 번호, 실패면 NONE.
        uint32_t addPart(uint32_t node, StringView part, const StageRegistry& registry, AssetManager* assets);
        uint32_t removePart(uint32_t node, StringView part, const StageRegistry& registry, AssetManager* assets);
        /// 열쇠를 바꿉니다(빈 것 = 열쇠 없앰). '/'·'@' 가 들거나 장 안에서 겹치면 false. 품은 안쪽·펼친 노드의 경로도 따라 바뀝니다.
        /// 이 노드를 가리키는 참조 칸은 엔티티로 이어져 있어 write 가 새 열쇠로 씁니다.
        bool setKey(uint32_t node, StringView key);

    private:
        struct Node {
            ScopedEntity owner{ nullptr };
            /// 장 안 전체 경로(품은 노드는 "품은/안쪽"). 열쇠 없는 노드는 빈 것, 열쇠 없는 노드가 품은 것은 '#' 로 시작(찾지 못함).
            String path;
            /// 파일에 적힌 자기 열쇠.
            String key;
            /// 품은 장 경로(이 노드가 품었으면).
            String embed;
            int32_t parent = -1;
            /// 맨 위 기록의 노드면 -1, 품은 노드면 그것을 품은 맨 위 노드 번호.
            int32_t embedRoot = -1;
            uint32_t firstPart = 0;
            uint32_t partCount = 0;
            /// 펼치기로 만든 노드(write 가 쓰지 않음).
            bool expanded = false;
            /// 변하지 않는 노드 번호(기록의 id, 툴이 매김). 놓기·find 는 쓰지 않습니다.
            uint64_t id = 0;
            /// 이 노드를 바로 품은 노드 번호(맨 위 기록의 노드면 -1). 안쪽 노드 번호의 범위(scope)를 셉니다.
            int32_t embedder = -1;
            /// 품었으면 품은 기록과 그 핸들(다시 놓을 때 조각에 다시 이음).
            const StageRecord* embedRecord = nullptr;
            UniquePtr<detail::ErasedRef> embedHold;
        };

        /// 애셋 칸의 (형식, 경로) 하나. 놓을 때까지 결과를 듭니다.
        struct AssetSlot {
            size_t type = 0;
            String path;
            AssetOrder order = 0;
            UniquePtr<StageAssetHold> hold;
            AssetLoadResult result = AssetLoadResult::OK;
            uint32_t detail = 0;
            bool done = false;
            /// 이 슬롯을 만든 칸(더 받을 것·넣기에 씀). 더 받는 슬롯이면 그것을 바란 칸.
            const StageFieldDesc* field = nullptr;
            /// 더 받는 슬롯이면 바란 슬롯 번호와 그 안 번호(-1 이면 칸의 슬롯).
            int32_t parent = -1;
            size_t joinIndex = 0;
        };
        /// 놓은 부품의 애셋 칸 경로(write 용).
        struct AssetPath {
            uint32_t node;
            const StageRegistry::Part* part;
            const StageFieldDesc* field;
            String path;
        };

        /// 기록(품은 것까지)의 애셋 칸 경로를 모아 슬롯을 만들고, 맥락이 만드는 것은 그 자리에서, 나머지는 assets 가 있으면 주문합니다.
        void gatherAssets(const StageRecord& record, const StageRegistry& registry, AssetManager* assets);
        /// 슬롯 하나가 끝남. 실패면 알림 한 번. 남은 것이 없으면 놓습니다.
        void assetDone(size_t slot, UniquePtr<StageAssetHold> hold, AssetLoadResult result, uint32_t detail);
        /// 놓기 몸통(애셋 슬롯이 다 끝난 뒤). append 면 있는 노드를 두고 뒤에 덧붙이며(insert) 뿌리의 부모는 attach 입니다.
        bool placeRecord(const StageRecord& record, const StageRegistry& registry, bool append = false, int32_t attach = -1);
        /// 노드 칸을 옮깁니다(remap[옛 번호] = 새 번호, NONE 이면 버림 — 엔티티가 죽음). 부모·품은 번호·열쇠 표·애셋 경로를 고칩니다.
        void shiftNodes(const Array<uint32_t>& remap);

        Array<Node> nodes;
        /// 노드마다 붙인 부품(firstPart·partCount 로 나눔).
        Array<const StageRegistry::Part*> parts;
        HashMap<uint64_t, uint32_t> byKey;
        Array<UniquePtr<AssetSlot>> assetSlots;
        uint32_t assetsLeft = 0;
        Array<AssetPath> assetPaths;
        const StageRegistry* pendingRegistry = nullptr;
        /// insert 가 애셋을 모으는 중(모으기가 있는 슬롯·경로를 지우지 않음).
        bool appending = false;

        State state_ = State::EMPTY;
        Reason reason_ = Reason::NONE;
        uint32_t failures_ = 0;
        /// 지금 다루는 등록표가 편집 표식인지(load·place·모으기·놓기에서 기억). 켜져 있으면 데이터 오류 알림이 디버그 중단 없이 LOGWARN.
        bool editing_ = false;
        AssetLoadResult loadResult_ = AssetLoadResult::OK;
        uint32_t loadDetail_ = 0;
        Stats stats_;

        AssetManager* manager = nullptr;
        AssetOrder order = 0;
        AssetRef<StageRecord> held;
    };

    // ---------------------------------------------------------------- 템플릿 껍데기

    template<auto M> StageFieldDesc StageRegistry::field(const char* name, std::initializer_list<const char*> oldNames) {
        using Member = detail::StageMemberOf<decltype(M)>;
        using C = typename Member::Class;
        using U = typename Member::Type;
        static_assert(!std::is_enum_v<U>, "enum 칸은 StageRegistry::enumField 로 등록합니다");
        StageFieldDesc d;
        d.name = name;
        for (const char* o : oldNames) { d.oldNames.emplaceBack(o); }
        if constexpr (detail::StageAssetRefOf<U>::VALUE) {
            using T = typename detail::StageAssetRefOf<U>::Type;
            d.type = StageFieldType::ASSET;
            d.assetType = typeId<T>();
            d.assetLoad = &StageAssetOrder<T>::load;
            d.assetAssign = +[](void* member, const StageAssetHold* hold) {
                *static_cast<AssetRef<T>*>(member) = static_cast<const StageAssetRef<T>*>(hold)->ref;
            };
        }
        else {
            static_assert(detail::StageFieldTypeOf<U>::VALID,
                          "장 칸 형식이 아닌 멤버 타입입니다(bool·int32·uint32·float·vec2~4·quat·string·enum·Entity·AssetRef)");
            d.type = detail::StageFieldTypeOf<U>::VALUE;
        }
        d.address = +[](void* part) -> void* { return &(static_cast<C*>(part)->*M); };
        return d;
    }

    template<auto Set, auto Get> StageFieldDesc StageRegistry::property(const char* name, std::initializer_list<const char*> oldNames) {
        using Setter = detail::StageSetterOf<decltype(Set)>;
        using C = typename Setter::Class;
        using U = typename Setter::Type;
        static_assert(std::is_same_v<decltype(Get), U (*)(const C&)>, "Get 은 U(const C&) 이어야 합니다");
        static_assert(detail::StageFieldTypeOf<U>::VALID && !std::is_same_v<U, Entity>,
                      "접근자 칸 형식이 아닙니다(bool·int32·uint32·float·vec2~4·quat·string, enum 은 enumProperty)");
        StageFieldDesc d;
        d.name = name;
        for (const char* o : oldNames) { d.oldNames.emplaceBack(o); }
        d.type = detail::StageFieldTypeOf<U>::VALUE;
        d.set = +[](void* part, const void* value) -> bool { return Set(*static_cast<C*>(part), *static_cast<const U*>(value)); };
        d.get = +[](const void* part, void* value) { *static_cast<U*>(value) = Get(*static_cast<const C*>(part)); };
        return d;
    }

    template<auto Set, auto Get> StageFieldDesc StageRegistry::enumProperty(const char* name, std::initializer_list<StageEnumName> names,
                                                                             std::initializer_list<const char*> oldNames) {
        using Setter = detail::StageSetterOf<decltype(Set)>;
        using C = typename Setter::Class;
        using U = typename Setter::Type;
        static_assert(std::is_enum_v<U>, "enumProperty 는 enum 값에만 씁니다");
        static_assert(std::is_same_v<decltype(Get), U (*)(const C&)>, "Get 은 U(const C&) 이어야 합니다");
        StageFieldDesc d;
        d.name = name;
        for (const char* o : oldNames) { d.oldNames.emplaceBack(o); }
        d.type = StageFieldType::ENUM;
        d.enumBytes = uint8_t(sizeof(U));
        d.enumSigned = std::is_signed_v<std::underlying_type_t<U>>;
        d.enumNames.assign(names.begin(), names.size());
        d.set = +[](void* part, const void* value) -> bool { return Set(*static_cast<C*>(part), U(*static_cast<const int64_t*>(value))); };
        d.get = +[](const void* part, void* value) { *static_cast<int64_t*>(value) = int64_t(Get(*static_cast<const C*>(part))); };
        return d;
    }

    template<auto M> StageFieldDesc StageRegistry::enumField(const char* name, std::initializer_list<StageEnumName> names,
                                                             std::initializer_list<const char*> oldNames) {
        using Member = detail::StageMemberOf<decltype(M)>;
        using C = typename Member::Class;
        using U = typename Member::Type;
        static_assert(std::is_enum_v<U>, "enumField 는 enum 멤버에만 씁니다");
        StageFieldDesc d;
        d.name = name;
        for (const char* o : oldNames) { d.oldNames.emplaceBack(o); }
        d.type = StageFieldType::ENUM;
        d.enumBytes = uint8_t(sizeof(U));
        d.enumSigned = std::is_signed_v<std::underlying_type_t<U>>;
        d.enumNames.assign(names.begin(), names.size());
        d.address = +[](void* part) -> void* { return &(static_cast<C*>(part)->*M); };
        return d;
    }

    template<auto M0, auto M1, auto... Ms> StageFieldDesc StageRegistry::nestedField(const char* name, std::initializer_list<const char*> oldNames) {
        using C = typename detail::StageMemberOf<decltype(M0)>::Class;
        using U = std::remove_reference_t<decltype(((static_cast<C*>(nullptr)->*M0 .* M1) .* ... .* Ms))>;
        static_assert(!std::is_enum_v<U>, "enum 칸은 StageRegistry::nestedEnumField 로 등록합니다");
        static_assert(detail::StageFieldTypeOf<U>::VALID,
                      "중첩 칸 형식이 아닌 멤버 타입입니다(bool·int32·uint32·float·vec2~4·quat·string·enum·Entity)");
        StageFieldDesc d;
        d.name = name;
        for (const char* o : oldNames) { d.oldNames.emplaceBack(o); }
        d.type = detail::StageFieldTypeOf<U>::VALUE;
        d.address = +[](void* part) -> void* { return &((static_cast<C*>(part)->*M0 .* M1) .* ... .* Ms); };
        return d;
    }

    template<auto M0, auto M1, auto... Ms, class H, class>
    StageFieldDesc StageRegistry::nestedField(const char* name, const H& hint, std::initializer_list<const char*> oldNames) {
        using C = typename detail::StageMemberOf<decltype(M0)>::Class;
        using U = std::remove_reference_t<decltype(((static_cast<C*>(nullptr)->*M0 .* M1) .* ... .* Ms))>;
        static_assert(UiHintFits<H, U>::value, "UI 힌트 꼬리표가 칸 타입과 맞지 않습니다(yr_ui_hint.h 의 UiHintFits)");
        StageFieldDesc d = nestedField<M0, M1, Ms...>(name, oldNames);
        d.hint = uiHintOf(hint);
        return d;
    }

    template<auto M0, auto M1, auto... Ms> StageFieldDesc StageRegistry::nestedEnumField(const char* name, std::initializer_list<StageEnumName> names,
                                                                                         std::initializer_list<const char*> oldNames) {
        using C = typename detail::StageMemberOf<decltype(M0)>::Class;
        using U = std::remove_reference_t<decltype(((static_cast<C*>(nullptr)->*M0 .* M1) .* ... .* Ms))>;
        static_assert(std::is_enum_v<U>, "nestedEnumField 는 enum 멤버에만 씁니다");
        StageFieldDesc d;
        d.name = name;
        for (const char* o : oldNames) { d.oldNames.emplaceBack(o); }
        d.type = StageFieldType::ENUM;
        d.enumBytes = uint8_t(sizeof(U));
        d.enumSigned = std::is_signed_v<std::underlying_type_t<U>>;
        d.enumNames.assign(names.begin(), names.size());
        d.address = +[](void* part) -> void* { return &((static_cast<C*>(part)->*M0 .* M1) .* ... .* Ms); };
        return d;
    }

    template<auto M0, auto M1, auto... Ms, class H, class>
    StageFieldDesc StageRegistry::nestedEnumField(const char* name, std::initializer_list<StageEnumName> names, const H& hint,
                                                  std::initializer_list<const char*> oldNames) {
        using C = typename detail::StageMemberOf<decltype(M0)>::Class;
        using U = std::remove_reference_t<decltype(((static_cast<C*>(nullptr)->*M0 .* M1) .* ... .* Ms))>;
        static_assert(UiHintFits<H, U>::value, "UI 힌트 꼬리표가 칸 타입과 맞지 않습니다(yr_ui_hint.h 의 UiHintFits)");
        StageFieldDesc d = nestedEnumField<M0, M1, Ms...>(name, names, oldNames);
        d.hint = uiHintOf(hint);
        return d;
    }

    template<class T, uint32_t periodMS, int priority, Reap reap>
    bool StageRegistry::registerPart(const char* name, std::initializer_list<StageFieldDesc> fields, uint64_t layoutHash) {
        Part p;
        p.name = name ? name : "";
        p.typeId = typeId<T>();
        p.fields.assign(fields.begin(), fields.size());
        p.layoutHash = layoutHash;
        if (editing_) {
            // 편집 표식: update 를 돌리지 않고 준비 훅을 부르지 않음
            p.add = +[](void*, const Entity& e) -> void* { return e.addComponent<T, NEVER, priority, reap>().operator->(); };
            p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<T, NEVER, priority, reap>().operator->(); };
            p.remove = +[](void*, const Entity& e) { e.removeComponent<T, NEVER, priority, reap>(); };
            p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<T, NEVER, priority, reap>::each(fn, user); };
            return registerPart(std::move(p));
        }
        p.add = +[](void*, const Entity& e) -> void* { return e.addComponent<T, periodMS, priority, reap>().operator->(); };
        p.get = +[](void*, const Entity& e) -> void* { return e.getComponent<T, periodMS, priority, reap>().operator->(); };
        p.remove = +[](void*, const Entity& e) { e.removeComponent<T, periodMS, priority, reap>(); };
        p.each = +[](void*, void (*fn)(void*, void*, const Entity&), void* user) { Manager<T, periodMS, priority, reap>::each(fn, user); };
        if constexpr (tmp::has_onReady_v<T, void(const Entity&)>) {
            p.ready = +[](void*, void* part, const Entity& e) { static_cast<T*>(part)->onReady(e); };
        }
        return registerPart(std::move(p));
    }

    template<auto M, class H, class> StageFieldDesc StageRegistry::field(const char* name, const H& hint, std::initializer_list<const char*> oldNames) {
        using U = typename detail::StageMemberOf<decltype(M)>::Type;
        static_assert(UiHintFits<H, U>::value, "UI 힌트 꼬리표가 칸 타입과 맞지 않습니다(yr_ui_hint.h 의 UiHintFits)");
        StageFieldDesc d = field<M>(name, oldNames);
        d.hint = uiHintOf(hint);
        return d;
    }

    template<auto M, class H, class> StageFieldDesc StageRegistry::enumField(const char* name, std::initializer_list<StageEnumName> names, const H& hint,
                                                                      std::initializer_list<const char*> oldNames) {
        using U = typename detail::StageMemberOf<decltype(M)>::Type;
        static_assert(UiHintFits<H, U>::value, "UI 힌트 꼬리표가 칸 타입과 맞지 않습니다(yr_ui_hint.h 의 UiHintFits)");
        StageFieldDesc d = enumField<M>(name, names, oldNames);
        d.hint = uiHintOf(hint);
        return d;
    }

    template<auto Set, auto Get, class H, class> StageFieldDesc StageRegistry::property(const char* name, const H& hint,
                                                                                 std::initializer_list<const char*> oldNames) {
        using U = typename detail::StageSetterOf<decltype(Set)>::Type;
        static_assert(UiHintFits<H, U>::value, "UI 힌트 꼬리표가 칸 타입과 맞지 않습니다(yr_ui_hint.h 의 UiHintFits)");
        StageFieldDesc d = property<Set, Get>(name, oldNames);
        d.hint = uiHintOf(hint);
        return d;
    }

    template<auto Set, auto Get, class H, class> StageFieldDesc StageRegistry::enumProperty(const char* name, std::initializer_list<StageEnumName> names,
                                                                                     const H& hint, std::initializer_list<const char*> oldNames) {
        using U = typename detail::StageSetterOf<decltype(Set)>::Type;
        static_assert(UiHintFits<H, U>::value, "UI 힌트 꼬리표가 칸 타입과 맞지 않습니다(yr_ui_hint.h 의 UiHintFits)");
        StageFieldDesc d = enumProperty<Set, Get>(name, names, oldNames);
        d.hint = uiHintOf(hint);
        return d;
    }
}

#endif // YR_STAGE_H_
