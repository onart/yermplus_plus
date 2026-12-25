#ifndef YR_ASSET_MANAGER_H_
#define YR_ASSET_MANAGER_H_

// 애셋 관리자(spec-07a K3). 읽기 층(platform/yr_file.h 의 팩) → 로더(형식 하나, AssetLoader<T>) → 관리자(의존 해결, 자명한 공유).
//
//   AssetManager assets(2);                       // 작업 스레드 2
//   assets.addLoader<Blob>();                     // 쓸 형식의 로더를 명시적으로 등록
//   assets.load<Blob>("ui/layout.xml", [](AssetRef<Blob> b, AssetLoadResult r, uint32_t detail) { ... });
//   AssetReceipt<Blob> slot;
//   assets.order<Blob>("ui/strings.bin", &slot);  // 다 되면 프레임 맨 앞에 slot 에 들어감
//   assets.wait(slot.order());                    // 또는 지금 그 자리에서 기다림
//
// 불러오기의 단계(로더 계약은 아래 AssetLoader):
//   1. 작업 스레드: 팩에서 바이트를 읽고(readAsset(type, path)), 의존이 있는 형식이면 의존 목록만 냄.
//   2. 작업 스레드: decode(바이트 → 중간 결과). 의존이 있는 형식은 1 이 끝난 뒤 따로 넣어 의존들의 work 와 동시에 돕니다.
//   3. 관리자 스레드: 의존들이 다 만들어진 뒤 create(중간 결과, 의존 핸들 → T). GPU 생성은 여기서 합니다.
// 단계가 넘어가는 것(작업 풀의 완료 콜백)과 결과를 넣는 것은 모두 관리자를 가진 스레드에서, 아래 둘 중 한 때에만 일어납니다.
//   - 프레임 맨 앞(PRIORITY_ASSET 의 Updatee). 관리자가 일이 남은 동안만 스스로 겁니다.
//   - wait(주문) 또는 기한 대기(AssetDeadline)의 자리. 그 주문의 의존 나무에 든 work 만 끝내고 그 주문만 넣습니다.
//
// 공유: 같은 (타입, 경로)는 누군가 핸들을 쥔 동안 같은 객체를 돌려줍니다(약한 기록). 다 놓으면 바로 내려가고 다음 청은 새로 읽습니다.
//       애셋에서 온 객체는 불변이라 공유해도 됩니다(spec-07 축 6). 경로는 ASCII 소문자로 접어 셉니다.
//       한 식별자는 한때 한 T 로만 듭니다(한 타입에 로더가 여럿일 때, 예: 소리 꼴별 타입). 다른 T 로 청하면 TYPE_MISMATCH.
// 실패: 빈 핸들 + AssetLoadResult + 세부 값(READ 면 AssetReason, DECODE 면 로더가 정한 값, DEPENDENCY 면 의존의 AssetLoadResult).
//
// MT: AssetManagerMT 는 결과가 SharedPtrMT(원자 카운터)라 핸들을 다른 스레드로 넘겨도 됩니다. 관리자 자체는 두 판 모두
//     만든 스레드(관리자 스레드) 하나에서만 부릅니다. 표는 그 스레드에서만 고치므로(마지막 참조가 놓여도 표를 건드리지 않음) 잠금이 없습니다.
//
// 고쳐 쓰기(spec-17 T4 — 툴만, 엔진은 스스로 부르지 않음): enableReload 를 켜면 만들어진 기록이 자기 의존 식별자를 들고(거꾸로 간선을
// 그때 셈 — 켜지 않은 게임 런타임은 비용 0), reload(식별자들)가 살아 있는 것과 그것을 쓰는 살아 있는 것을 같은 로더 길로 따로 다시
// 만듭니다. 다 읽고 디코드되면 한 번(관리자 스레드, 펌프 안)에 의존 사슬마다 아래에서 위로 create 하며 옛 Block 안 T 와 내용을
// 맞바꿉니다(핸들·주소 그대로 — 든 쪽이 그대로 새 내용을 봄, 옛 내용은 새 객체 쪽에 실려 놓이고 GPU 는 지연 해제). 사슬 안 하나라도
// 실패하면 그 사슬은 그 자리에서 옛 것으로 되돌립니다. 맞바꾸기는 T 의 이동 대입(세 번 옮겨 맞바꿈), 로더가 replace 를 두었으면
// 그것이고, 둘 다 없거나 STREAMED 면 NOT_RELOADABLE 입니다. reattachPack 은 관리자의 일을 다 끝낸 뒤 팩의 표를 다시 읽습니다.

#include <cstdint>
#include "yr_function.h"
#include "yr_unique_ptr.h"
#include <type_traits>
#include <utility>
#include "yr_array.h"
#include "yr_string.h"
#include "yr_time.h"

#include "yr_pack_format.h"
#include "yr_shared_ptr.h"
#include "yr_type_id.h"

namespace yr {

    struct PackChange;

    /// 애셋 식별자: (타입, 가상 경로). 경로는 관리자가 ASCII 소문자로 접습니다.
    struct AssetId {
        AssetType type;
        String path;
    };

    /// 불러오기의 결과.
    enum class AssetLoadResult : uint32_t {
        /// 성공.
        OK,
        /// 바이트를 읽지 못함. 세부 값은 AssetReason.
        READ,
        /// 그 타입의 로더가 관리자에 없음.
        NO_LOADER,
        /// 로더가 거절함(dependencies·decode·create). 세부 값은 로더가 정함.
        DECODE,
        /// 의존 애셋 하나가 실패함. 세부 값은 그 의존의 AssetLoadResult.
        DEPENDENCY,
        /// 의존이 돌고 돎. 굽는 도구가 막아야 하는 것이라 디버그 알림도 냅니다.
        CYCLE,
        /// 수령 자리의 주문이 취소됨(cancel). 콜백형에는 오지 않습니다.
        CANCELLED,
        /// 같은 (타입, 경로)를 지금 다른 T 로 들고 있음(예: 같은 소리를 Sound 와 StreamSound 로). 그것을 다 놓은 뒤에는 됩니다.
        TYPE_MISMATCH,
        /// 고쳐 쓰기(reload)를 받지 않는 형식(이동 대입도 로더의 replace 도 없음, 또는 STREAMED).
        NOT_RELOADABLE,
    };

    /// 고쳐 쓰기의 결과(AssetManager::reload). 살아 있지 않던 식별자는 어디에도 들지 않습니다.
    struct AssetReloadReport {
        struct Failure {
            AssetId id;
            AssetLoadResult result = AssetLoadResult::OK;
            uint32_t detail = 0;
        };
        /// 내용을 맞바꾼 것(쓰는 쪽으로 퍼진 것 포함, 접은 경로).
        Array<AssetId> swapped;
        /// 실패해 옛 내용 그대로인 것(그 사슬의 다른 것도 옛 내용 그대로 — swapped 에 없음).
        Array<Failure> failed;
    };

    /// 그래픽스 디바이스를 잃었다 되살렸을 때 애셋 관리자가 할 일(spec-62).
    enum class AssetDeviceLostMode : uint8_t {
        NONE,     // 아무것도 안 함(기본). 든 애셋의 GPU 자원은 빈 껍데기로 남음
        RELOAD,   // 로더의 create 가 GPU 자원을 직접 만든 살아 있는 애셋을 다시 읽음(아래 setDeviceLostMode)
    };

    /// 주문 번호. 0 은 없음입니다.
    using AssetOrder = uint64_t;

    /// 기한 대기. 주문한 뒤 기한이 지나도록 안 끝났으면, 그 프레임의 priority 시점에 그 자리에서 끝날 때까지 기다립니다.
    /// 프레임 수는 관리자의 프레임 맨 앞 펌프를 센 것이고, 시간은 Updator::now() 입니다.
    struct AssetDeadline {
        enum class Kind : uint32_t { FRAMES, TIME };
        Kind kind;
        int64_t frames;
        Duration time;
        /// 기다릴 프레임 안 우선도(yr_update_priority.h).
        int priority;

        static AssetDeadline afterFrames(int64_t n, int priority) { return { Kind::FRAMES, n, {}, priority }; }
        static AssetDeadline afterTime(Duration t, int priority) { return { Kind::TIME, 0, t, priority }; }
    };

    /// 형식 로더 계약(아래 정의의 머리 주석).
    template<class T> struct AssetLoader;

    template<class T> using AssetRef = SharedPtr<T, true>;
    template<class T> using AssetRefMT = SharedPtrMT<T, true>;

    namespace detail {
        template<class T, bool MT> using AssetRefOf = std::conditional_t<MT, SharedPtrMT<T, true>, SharedPtr<T, true>>;
        template<class T, bool MT> using AssetWeakOf = std::conditional_t<MT, WeakPtrMT<T>, WeakPtr<T>>;

        /// T 마다 다른 주소(로더·기록·핸들이 어느 T 의 것인지 가림). 한 타입에 로더가 여럿일 수 있어 타입만으로는 못 가립니다.
        /// 쓰기 가능한 변수입니다: 읽기 전용(constexpr)이면 같은 값이라 링커의 같은 자료 접기(MSVC /Gw + /OPT:ICF)가 T 들을 한 주소로 합칠 수 있음.
        template<class T> struct LoaderKey { static inline char id = 0; };
#if defined(YR_ENGINE_DLL)
        // 동적 꼴(spec-17 T5): 모듈마다 갈라지지 않게 엔진의 이름 표에서(typeId 와 같은 값 — 모듈마다 첫 호출 한 번)
        template<class T> inline const void* loaderKey() { return reinterpret_cast<const void*>(typeId<T>()); }
#else
        template<class T> constexpr const void* loaderKey() { return &LoaderKey<T>::id; }
#endif

        /// 타입을 지운 강한·약한 참조. 관리자 안에서만 씁니다.
        struct ErasedWeak {
            virtual ~ErasedWeak() = default;
            /// 살아 있으면 새 강한 참조, 아니면 nullptr.
            virtual struct ErasedRef* lock() const = 0;
            virtual bool expired() const = 0;
        };
        struct ErasedRef {
            virtual ~ErasedRef() = default;
            virtual ErasedRef* clone() const = 0;
            virtual ErasedWeak* weak() const = 0;
            /// 든 T 의 loaderKey.
            virtual const void* key() const = 0;
        };
        template<class T, bool MT> struct RefHolder;
        template<class T, bool MT> struct WeakHolder final : ErasedWeak {
            AssetWeakOf<T, MT> w;
            explicit WeakHolder(const AssetRefOf<T, MT>& r) : w(r) {}
            ErasedRef* lock() const override;
            bool expired() const override { return w.expired(); }
        };
        template<class T, bool MT> struct RefHolder final : ErasedRef {
            AssetRefOf<T, MT> r;
            explicit RefHolder(AssetRefOf<T, MT> v) : r(std::move(v)) {}
            ErasedRef* clone() const override { return new RefHolder(r); }
            ErasedWeak* weak() const override { return new WeakHolder<T, MT>(r); }
            const void* key() const override { return loaderKey<T>(); }
        };
        template<class T, bool MT> ErasedRef* WeakHolder<T, MT>::lock() const {
            AssetRefOf<T, MT> r = w.lock();
            return r ? new RefHolder<T, MT>(std::move(r)) : nullptr;
        }

        /// 지운 중간 결과.
        struct ErasedStaged {
            virtual ~ErasedStaged() = default;
        };
        template<class S> struct StagedHolder final : ErasedStaged {
            S s;
        };

        /// 의존 핸들들. create 가 받습니다. 순서는 dependencies 가 낸 목록의 순서입니다.
        template<bool MT>
        class AssetDepsOf {
        public:
            AssetDepsOf(const Array<AssetId>* ids, const Array<ErasedRef*>* refs) : ids(ids), refs(refs) {}
            size_t size() const { return ids->size(); }
            const AssetId& id(size_t i) const { return (*ids)[i]; }
            /// i 번 의존의 핸들. 타입이 다르면(그 의존을 U 가 아닌 T 로 만들었음) 빈 핸들.
            template<class U> AssetRefOf<U, MT> get(size_t i) const;
        private:
            const Array<AssetId>* ids;
            const Array<ErasedRef*>* refs;
        };

        /// 타입을 지운 로더(AssetLoader<T> 하나와 관리자 판 하나의 조합).
        struct ErasedLoader {
            virtual ~ErasedLoader() = default;
            /// 만드는 T 의 loaderKey.
            const void* key = nullptr;
            bool hasDependencies = false;
            /// 바이트를 통째로 읽지 않고 open 이 스스로 엶(STREAMED).
            bool streamed = false;
            /// 작업 스레드. streamed 일 때만. 실패면 nullptr.
            virtual ErasedStaged* open(const AssetId& id, uint32_t* detail) const = 0;
            /// 작업 스레드.
            virtual bool dependencies(const Array<uint8_t>& bytes, Array<AssetId>* out, uint32_t* detail) const = 0;
            /// 작업 스레드. 실패면 nullptr.
            virtual ErasedStaged* decode(Array<uint8_t>&& bytes, uint32_t* detail) const = 0;
            /// 관리자 스레드. staged 를 씁니다(지우지는 않음). 실패면 nullptr.
            virtual ErasedRef* create(ErasedStaged* staged, const Array<AssetId>& ids, const Array<ErasedRef*>& refs,
                                      uint32_t* detail) const = 0;
            /// 고쳐 쓰기를 받는가(아래 replace 가 됨).
            bool reloadable = false;
            /// 관리자 스레드. live 와 fresh 가 든 T 의 내용을 맞바꿉니다(다시 부르면 되돌림). reloadable 일 때만.
            virtual bool replace(ErasedRef* live, ErasedRef* fresh) const = 0;
        };

        /// 수령 자리의 상태. 자리가 힙에 들고 관리자가 가리킵니다(자리를 옮겨도 주소가 그대로).
        /// status 값은 AssetReceiptOf::Status 의 순서(EMPTY 0, WAITING 1, RECEIVED 2, FAILED 3)입니다.
        struct ReceiptState {
            class AssetManagerCore* manager = nullptr;
            AssetOrder order = 0;
            uint32_t status = 0;   // AssetReceiptOf::Status
            AssetLoadResult result = AssetLoadResult::OK;
            uint32_t detail = 0;
            ErasedRef* ref = nullptr;
            ~ReceiptState() { delete ref; }
        };

        /// 관리자의 타입과 무관한 몸통(yr_asset_manager.cpp).
        class AssetManagerCore {
        public:
            using Deliver = Function<void(ErasedRef* ref, AssetLoadResult result, uint32_t detail)>;

            explicit AssetManagerCore(uint32_t threads);
            ~AssetManagerCore();
            AssetManagerCore(const AssetManagerCore&) = delete;
            AssetManagerCore& operator=(const AssetManagerCore&) = delete;

            /// 주문을 지금 그 자리에서 끝냅니다(의존까지). 결과를 넣고(콜백을 부르거나 자리를 채움) true. 모르는(이미 넣었거나 취소한)
            /// 주문이면 false.
            bool wait(AssetOrder order);
            /// 주문을 거둡니다. 콜백은 불리지 않고, 수령 자리는 CANCELLED 가 됩니다. 불러오기는 다른 주문이 없으면 결과를 버립니다.
            void cancel(AssetOrder order);
            /// 프레임 맨 앞의 일(보통 관리자가 스스로 겁니다). 끝난 단계를 넘기고 다 된 주문을 넣습니다.
            void pump();
            /// 들고 있는 기록 수(살아 있는 공유 + 불러오는 중). 시험·진단용.
            size_t recordCount() const;
            /// 넣지 않은 주문 수. 시험·진단용.
            size_t orderCount() const;

            /// 고쳐 쓰기를 켭니다(머리말 "고쳐 쓰기"): 그 뒤에 만들어지는 기록이 의존 식별자를 듭니다. 애셋을 읽기 전에 켭니다.
            void enableReload();
            /// 살아 있는 ids(와 그것을 쓰는 살아 있는 것)를 다시 읽어 맞바꿉니다. 다 되면 프레임 맨 앞(펌프)에 done(보고). 살아 있는 것이
            /// 없으면 다음 펌프에 빈 보고. 돌려주는 번호는 식별용이고 wait·cancel 은 받지 않습니다. enableReload 전에 만든 것은 쓰는 쪽을 모릅니다.
            AssetOrder reload(const Array<AssetId>& ids, Function<void(const AssetReloadReport&)> done);
            /// 디바이스를 되살렸을 때의 모드(spec-62). 아무 때나 바꿀 수 있고, 이미 읽은 것에도 듣습니다.
            /// RELOAD 는 onDeviceRestored(yr_device_lost.h) 때 reload 와 같은 길로 다시 읽어 내용을 맞바꾸고, **다 읽을 때까지 그 자리에서
            /// 기다립니다**. 다시 읽는 것은 로더의 create 가 GPU 자원을 직접 만든 것(Texture·Font·MeshAsset 등)뿐이고, 그것을 의존으로 쓰기만
            /// 하는 것(ui::Document·ui::Atlas·SpriteSheet 등)은 그대로입니다(의존의 주소가 그대로라 새 내용을 봄).
            /// 관리자의 순서(PRIORITY_ASSET)가 앞이라 앱의 onDeviceRestored 는 새 애셋을 바로 씁니다. 핸들(AssetRef)은 그대로이고, 그 안의
            /// GPU 핸들을 복사해 둔 것과 그것으로 만든 세트도 로더의 replace 가 제자리에 채우면 삽니다. 로더의 create 가 의존의 GPU 핸들을
            /// 복사해 두기만 하면(직접 만들지 않으면) 제자리에 못 채운 때 옛것이 남으니, 복사 대신 의존의 참조를 드십시오.
            /// 실패한 것은 옛 내용 그대로이고 로그를 남깁니다.
            void setDeviceLostMode(AssetDeviceLostMode mode);
            /// 관리자의 일(읽기·디코드)을 다 끝낸 뒤 reattachAssetPack(path, changed) 를 부릅니다.
            bool reattachPack(const char* path, Array<PackChange>* changed);

        protected:
            void setLoader(AssetType type, ErasedLoader* loader);
            AssetOrder request(AssetType type, const void* key, const char* path, Deliver deliver, ReceiptState* receipt,
                               const AssetDeadline* deadline);
            void detachReceipt(ReceiptState* receipt);

        private:
            struct Impl;
            Impl* impl;
            template<class T, bool MT> friend class AssetReceiptOf;
        };

        template<class T, bool MT> class AssetReceiptOf;

        template<bool MT>
        class AssetManagerOf : public AssetManagerCore {
        public:
            /// 작업 스레드 threads 개(0 이면 주문 자리에서 바로 읽고 디코드함, web).
            explicit AssetManagerOf(uint32_t threads) : AssetManagerCore(threads) {}

            /// T 의 로더(AssetLoader<T>)를 등록합니다. 같은 T 를 다시 등록하면 바꿉니다(그 뒤 주문부터).
            /// 한 AssetType 에 T 여럿을 둘 수 있습니다(소리 꼴별 타입). 다만 의존(dependencies 가 낸 식별자)은 타입만 있으므로,
            /// 의존으로 쓰는 타입은 로더가 하나여야 합니다(없거나 여럿이면 DEPENDENCY + 세부 값 NO_LOADER).
            /// 문맥(Context)이 있는 로더는 아래 겹침으로만 등록합니다.
            template<class T> void addLoader();
            /// 문맥이 있는 로더(AssetLoader<T>::Context, 아래 계약)를 등록합니다. 문맥은 복사해 로더가 들고 모든 단계에 줍니다.
            /// 로더가 checkContext 를 두었고 그것이 거절하면 등록하지 않고 false(이전 로더 그대로). 그 밖에는 true.
            template<class T> bool addLoader(const typename AssetLoader<T>::Context& context);
            /// 콜백형. 다 되면 프레임 맨 앞(또는 wait)에 callback(핸들, 결과, 세부 값)을 이 스레드에서 부릅니다.
            template<class T>
            AssetOrder load(const char* path, Function<void(AssetRefOf<T, MT>, AssetLoadResult, uint32_t)> callback,
                            const AssetDeadline* deadline = nullptr);
            /// 수령형. 다 되면 receipt 에 넣습니다. receipt 가 다른 주문을 들고 있었으면 그것은 취소합니다.
            template<class T> AssetOrder order(const char* path, AssetReceiptOf<T, MT>* receipt, const AssetDeadline* deadline = nullptr);
        };

        /// 수령 자리. 이동만 되고, 소멸하면 주문을 취소합니다.
        template<class T, bool MT>
        class AssetReceiptOf {
        public:
            enum class Status : uint32_t {
                /// 주문이 없음.
                EMPTY,
                /// 주문했고 아직 안 들어옴.
                WAITING,
                /// 들어옴(ref() 가 핸들).
                RECEIVED,
                /// 실패하거나 취소됨(result()·detail()).
                FAILED,
            };
            AssetReceiptOf() = default;
            AssetReceiptOf(AssetReceiptOf&&) noexcept = default;
            AssetReceiptOf& operator=(AssetReceiptOf&& o) noexcept {
                if (this != &o) { reset(); state = std::move(o.state); }
                return *this;
            }
            ~AssetReceiptOf() { reset(); }

            Status status() const { return state ? Status(state->status) : Status::EMPTY; }
            AssetOrder order() const { return state ? state->order : 0; }
            AssetLoadResult result() const { return state ? state->result : AssetLoadResult::OK; }
            uint32_t detail() const { return state ? state->detail : 0; }
            /// 들어온 핸들(복사). 없으면 빈 핸들.
            AssetRefOf<T, MT> ref() const {
                if (!state || !state->ref) { return {}; }
                return static_cast<RefHolder<T, MT>*>(state->ref)->r;
            }
            /// 주문을 취소하고 비웁니다.
            void reset() {
                if (state && state->manager) { state->manager->detachReceipt(state.get()); }
                state.reset();
            }
        private:
            friend class AssetManagerOf<MT>;
            UniquePtr<ReceiptState> state;
        };
    }

    /// 형식 로더 계약. 형식마다 특수화합니다(엔진 형식은 그 모듈에서, 게임 형식은 게임이 BLOB 위에서).
    ///
    ///   template<> struct AssetLoader<T> {
    ///       static constexpr AssetType TYPE = ...;          // 이 형식의 식별자 타입
    ///       static constexpr bool HAS_DEPENDENCIES = ...;   // false 면 dependencies 를 부르지 않고 읽기·디코드를 한 work 로
    ///       using Staged = ...;                             // decode → create 사이의 중간 결과(이동 가능)
    ///       // 작업 스레드. 머리만 보고 의존 식별자를 냅니다. HAS_DEPENDENCIES 일 때만 불립니다. 실패면 false(+ 세부 값).
    ///       static bool dependencies(const Array<uint8_t>& bytes, Array<AssetId>* out, uint32_t* detail);
    ///       // 작업 스레드. 읽기·풀기·디코드. GPU 를 만지지 않습니다.
    ///       static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t* detail);
    ///       // 관리자 스레드(tick). 의존이 다 만들어진 뒤. GPU 리소스는 여기서 고정(불변)으로 만듭니다. T 는 기본 생성이 되어야 합니다
    ///       // (관리자가 힙에 기본 생성한 것을 out 으로 주고 그 자리에 둡니다 — 이동·복사가 없어도 됨). 실패하면 그 객체는 버립니다.
    ///       template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>& deps, T* out, uint32_t* detail);
    ///   };
    ///
    /// 등록 때 윗단이 건넬 것이 있는 형식(변환기가 쓸 파이프라인 등)은 Context 를 둡니다. 그러면 addLoader<T>(context) 로만 등록하고,
    /// 모든 단계가 맨 앞 인자로 const Context& 를 받습니다(dependencies(context, bytes, …), decode(context, …), create<MT>(context, …),
    /// STREAMED 면 open(context, …)). 작업 스레드 단계도 받으므로 문맥이 가리키는 것은 등록 동안 바뀌지 않아야 합니다.
    ///       using Context = ...;                            // 복사 가능
    ///       // 선택. addLoader 때 한 번. false 면 등록하지 않음(알림은 로더가).
    ///       static bool checkContext(const Context& context);
    ///
    /// 조금씩 읽는 형식(STREAM 소리처럼 바이트를 통째로 받지 않고 팩 영역 위의 창을 들 것)은 STREAMED 를 둡니다. 그러면
    /// 관리자가 읽지 않고, dependencies·decode 대신 open 이 작업 스레드에서 불립니다(의존 없음). 압축 영역이면 열기가 실패합니다.
    ///       static constexpr bool STREAMED = true;
    ///       // 작업 스레드. 실패면 false. 그때 lastAssetReason() 이 NONE 이 아니면 READ(세부 값은 그 이유), 아니면 DECODE.
    ///       static bool open(const AssetId& id, Staged* out, uint32_t* detail);
    ///
    /// 고쳐 쓰기(관리자의 reload)를 받을 형식이 이동 대입이 안 되면(Material 등) replace 를 둡니다. live 와 fresh 의 내용을 맞바꿔야 하고
    /// (fresh 에 옛 내용이 남음 — 사슬이 실패하면 다시 불러 되돌림), 문맥이 있으면 맨 앞에 받습니다. 관리자 스레드에서 불립니다.
    ///       static bool replace(T* live, T&& fresh);
    ///
    /// 로더는 의존을 따라 읽지 않습니다(목록만 냄). 같은 바이트면 같은 결과여야 합니다(자명한 공유의 전제).
    template<class T> struct AssetLoader;

    /// BLOB 형식: 바이트 그대로. 게임이 정의한 형식은 이 위에서 읽습니다.
    struct Blob {
        Array<uint8_t> bytes;
    };

    template<> struct AssetLoader<Blob> {
        static constexpr AssetType TYPE = AssetType::BLOB;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = Array<uint8_t>;
        static bool dependencies(const Array<uint8_t>&, Array<AssetId>*, uint32_t*) { return true; }
        static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t*) { *out = std::move(bytes); return true; }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, Blob* out, uint32_t*) {
            out->bytes = std::move(staged);
            return true;
        }
    };

    using AssetManager = detail::AssetManagerOf<false>;
    using AssetManagerMT = detail::AssetManagerOf<true>;
    template<class T> using AssetReceipt = detail::AssetReceiptOf<T, false>;
    template<class T> using AssetReceiptMT = detail::AssetReceiptOf<T, true>;

    // ---------------------------------------------------------------- 템플릿 껍데기(타입 씌우기만)

    namespace detail {
        template<bool MT> template<class U>
        AssetRefOf<U, MT> AssetDepsOf<MT>::get(size_t i) const {
            if (i >= refs->size() || !(*refs)[i] || (*refs)[i]->key() != loaderKey<U>()) { return {}; }
            return static_cast<RefHolder<U, MT>*>((*refs)[i])->r;
        }

        /// 로더가 STREAMED 를 두었는가(없으면 false).
        template<class L, class = void> struct StreamedOf { static constexpr bool value = false; };
        template<class L> struct StreamedOf<L, std::void_t<decltype(L::STREAMED)>> { static constexpr bool value = L::STREAMED; };

        /// 로더가 Context 를 두었는가(없으면 자리만 차지하는 빈 타입).
        struct NoContext {};
        template<class L, class = void> struct ContextOf { static constexpr bool value = false; using type = NoContext; };
        template<class L> struct ContextOf<L, std::void_t<typename L::Context>> { static constexpr bool value = true; using type = typename L::Context; };
        /// 로더가 replace 를 두었는가(문맥 있는 꼴 replace(context, T*, T&&) 또는 없는 꼴 replace(T*, T&&)).
        template<class L, class T, class = void> struct ReplaceOf { static constexpr bool value = false; };
        template<class L, class T> struct ReplaceOf<L, T, std::void_t<decltype(L::replace(std::declval<T*>(), std::declval<T&&>()))>> {
            static constexpr bool value = true;
        };
        template<class L, class T, class = void> struct ReplaceWithContextOf { static constexpr bool value = false; };
        template<class L, class T>
        struct ReplaceWithContextOf<L, T, std::void_t<decltype(L::replace(std::declval<const typename L::Context&>(), std::declval<T*>(), std::declval<T&&>()))>> {
            static constexpr bool value = true;
        };
        /// 로더가 checkContext 를 두었는가.
        template<class L, class = void> struct CheckContextOf { static constexpr bool value = false; };
        template<class L> struct CheckContextOf<L, std::void_t<decltype(L::checkContext(std::declval<const typename L::Context&>()))>> {
            static constexpr bool value = true;
        };

        template<class T, bool MT>
        struct LoaderOf final : ErasedLoader {
            using L = AssetLoader<T>;
            using C = typename ContextOf<L>::type;
            static constexpr bool STREAMED = StreamedOf<L>::value;
            static constexpr bool HAS_CONTEXT = ContextOf<L>::value;
            static_assert(!(STREAMED && L::HAS_DEPENDENCIES), "a STREAMED loader has no dependencies");
            static constexpr bool HAS_REPLACE = ReplaceOf<L, T>::value || ReplaceWithContextOf<L, T>::value;
            explicit LoaderOf(const C& c = C()) : context(c) {
                key = loaderKey<T>();
                hasDependencies = L::HAS_DEPENDENCIES;
                streamed = STREAMED;
                reloadable = !STREAMED && (HAS_REPLACE || (std::is_move_assignable_v<T> && std::is_default_constructible_v<T>));
            }
            bool replace(ErasedRef* live, ErasedRef* fresh) const override {
                T* a = static_cast<RefHolder<T, MT>*>(live)->r.get();
                T* b = static_cast<RefHolder<T, MT>*>(fresh)->r.get();
                if constexpr (STREAMED) { (void)a; (void)b; return false; }
                else if constexpr (ReplaceWithContextOf<L, T>::value) { return L::replace(context, a, std::move(*b)); }
                else if constexpr (ReplaceOf<L, T>::value) { return L::replace(a, std::move(*b)); }
                else if constexpr (std::is_move_assignable_v<T> && std::is_default_constructible_v<T>) {
                    // 세 번 옮겨 맞바꿈(다시 부르면 되돌림)
                    T held;
                    held = std::move(*a);
                    *a = std::move(*b);
                    *b = std::move(held);
                    return true;
                }
                else { (void)a; (void)b; return false; }
            }
            ErasedStaged* open(const AssetId& id, uint32_t* detail) const override {
                if constexpr (STREAMED) {
                    auto h = makeUnique<StagedHolder<typename L::Staged>>();
                    bool ok;
                    if constexpr (HAS_CONTEXT) { ok = L::open(context, id, &h->s, detail); }
                    else { ok = L::open(id, &h->s, detail); }
                    if (!ok) { return nullptr; }
                    return h.release();
                }
                else {
                    (void)id; (void)detail;
                    return nullptr;
                }
            }
            bool dependencies(const Array<uint8_t>& bytes, Array<AssetId>* out, uint32_t* detail) const override {
                if constexpr (STREAMED) { (void)bytes; (void)out; (void)detail; return true; }
                else if constexpr (HAS_CONTEXT) { return L::dependencies(context, bytes, out, detail); }
                else { return L::dependencies(bytes, out, detail); }
            }
            ErasedStaged* decode(Array<uint8_t>&& bytes, uint32_t* detail) const override {
                if constexpr (STREAMED) { (void)bytes; (void)detail; return nullptr; }
                else {
                    auto h = makeUnique<StagedHolder<typename L::Staged>>();
                    bool ok;
                    if constexpr (HAS_CONTEXT) { ok = L::decode(context, std::move(bytes), &h->s, detail); }
                    else { ok = L::decode(std::move(bytes), &h->s, detail); }
                    if (!ok) { return nullptr; }
                    return h.release();
                }
            }
            ErasedRef* create(ErasedStaged* staged, const Array<AssetId>& ids, const Array<ErasedRef*>& refs,
                              uint32_t* detail) const override {
                // 힙에 기본 생성한 것을 그 자리에서 채웁니다(이동할 수 없는 T — Material 등 — 도 됨).
                AssetRefOf<T, MT> ref;
                if constexpr (MT) { ref = makeSharedMT<T, true>(); }
                else { ref = makeShared<T, true>(); }
                auto&& s = std::move(static_cast<StagedHolder<typename L::Staged>*>(staged)->s);
                bool ok;
                if constexpr (HAS_CONTEXT) { ok = L::template create<MT>(context, std::move(s), AssetDepsOf<MT>(&ids, &refs), ref.get(), detail); }
                else { ok = L::template create<MT>(std::move(s), AssetDepsOf<MT>(&ids, &refs), ref.get(), detail); }
                if (!ok) { return nullptr; }
                return new RefHolder<T, MT>(std::move(ref));
            }
            C context;
        };

        template<bool MT> template<class T>
        void AssetManagerOf<MT>::addLoader() {
            static_assert(!ContextOf<AssetLoader<T>>::value, "a loader with a Context is registered with addLoader<T>(context)");
            setLoader(AssetLoader<T>::TYPE, new LoaderOf<T, MT>());
        }

        template<bool MT> template<class T>
        bool AssetManagerOf<MT>::addLoader(const typename AssetLoader<T>::Context& context) {
            if constexpr (CheckContextOf<AssetLoader<T>>::value) {
                if (!AssetLoader<T>::checkContext(context)) { return false; }
            }
            setLoader(AssetLoader<T>::TYPE, new LoaderOf<T, MT>(context));
            return true;
        }

        template<bool MT> template<class T>
        AssetOrder AssetManagerOf<MT>::load(const char* path, Function<void(AssetRefOf<T, MT>, AssetLoadResult, uint32_t)> callback,
                                            const AssetDeadline* deadline) {
            Deliver d = [cb = std::move(callback)](ErasedRef* ref, AssetLoadResult r, uint32_t detail) {
                if (!cb) { return; }
                cb(ref ? static_cast<RefHolder<T, MT>*>(ref)->r : AssetRefOf<T, MT>(), r, detail);
            };
            return request(AssetLoader<T>::TYPE, loaderKey<T>(), path, std::move(d), nullptr, deadline);
        }

        template<bool MT> template<class T>
        AssetOrder AssetManagerOf<MT>::order(const char* path, AssetReceiptOf<T, MT>* receipt, const AssetDeadline* deadline) {
            receipt->reset();
            receipt->state = makeUnique<ReceiptState>();
            return request(AssetLoader<T>::TYPE, loaderKey<T>(), path, {}, receipt->state.get(), deadline);
        }
    }
}

#endif // YR_ASSET_MANAGER_H_
