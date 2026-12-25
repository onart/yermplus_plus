#ifndef YR_SCRIPT_RUNTIME_H_
#define YR_SCRIPT_RUNTIME_H_

// 해석 단위 싣기(spec-51 JR5). 원본 글 → 컴파일(ScriptCompiler) → 부품마다 타입 지운 저장소(SoftManager) → StageRegistry 등록.
// 빌드 옵션 YERM_SCRIPT_RUNTIME(코드 정의 YR_SCRIPT_RUNTIME, 기본 ON)을 끄면 src/script 를 짓지 않아 부르는 코드는 링크되지 않습니다.
// 장 파일·인스펙터·편집 API 는 굽기 부품과 같은 길로 해석 부품을 붙이고, 수명 훅(update·onReady·onDestroy)은 저장소가 VM 으로 부릅니다.
//
//   ScriptRuntime rt(registry, scriptApiModules, scriptApiModuleCount);     // 등록표를 쓰는 동안 살아 있어야 함
//   ScriptUnit* u = rt.addUnit("mods/hello", ScriptPermissions::modded());
//   u->addSource("hello.yrs", text);                                         // 원본 배달(팩·서버에서 꺼내는 길은 앱 몫)
//   u->setSchedule("Spin", 0, 10);                                           // 프로젝트 부품 표(없으면 주기 0·priority 0·MarkCompact)
//   if (!rt.load(u)) { for (const String& d : u->diagnostics()) { … } }
//   … 장을 불러 놓으면 Updator 가 부품 update 를 돌림
//
// 원본 배달·기기 캐시(spec-51 JR5c)
//   u->addBundle(bytes.data(), bytes.size());          // 원본 묶음(ScriptBundle — 팩 애셋 SCRIPT "scripts/<단위>.yrscript", readAsset 으로)
//   u->setCache(saved.data(), saved.size());           // 앞서 saveCache 로 받아 앱이 저장해 둔 바이트(없으면 안 부름)
//   rt.load(u);                                        // 열쇠가 맞으면 컴파일 대신 캐시를 씀(fromCache)
//   if (!u->fromCache()) { u->saveCache(&saved); … }    // 저장 자리(파일·IndexedDB 등)는 앱 몫
// - 캐시 열쇠 = 원본 해시(경로·글·차례) + 권한 표의 컴파일에 드는 칸(열린 모듈·뺀 심볼·바깥 꼬리표) + 엔진 API 표 지문(ScriptApi::fingerprint)
//   + 캐시 형식. 하나라도 다르면 조용히 다시 컴파일합니다(권한을 좁힌 뒤 넓은 권한으로 지은 캐시를 쓰지 않게). 상한은 열쇠에 들지 않음(실행 때 검).
// 팩 도움 함수(spec-51 JR6d): 앱이 팩을 붙이고(attachAssetPack — 엔진은 팩을 찾지 않음) 단위 이름과 권한을 주면 위 차례를 한 번에 합니다.
//   const ScriptPermissions mods = ScriptPermissions::modded();
//   const ScriptPackUnit units[] = { { "mods", &mods } };
//   rt.loadPackUnits(units, 1, storageFolder(StorageKind::CACHE));   // 캐시 폴더(끝에 /, 빈 글이면 캐시 안 씀 — platform/yr_storage.h)
// - 단위마다 SCRIPT "scripts/<이름 — ASCII 소문자>.yrscript"(Export 가 쓰는 자리) → addUnit → addBundle → <폴더><이름 소문자>.yrscache 가 있으면
//   setCache → load, 원본에서 지었으면 saveCache 를 그 파일에(writeFileAtomic). 못 실은 단위(팩에 없음·틀린 묶음·서명·컴파일 오류)는
//   진단을 FAILURE 로그로 남기고 건너뜀(그 단위만 — 다른 단위는 그대로). 정의는 yr_script_pack_units.cpp(플랫폼 파일 층을 쓰는 곳만 링크).
// - 캐시는 기기 안에서 그 원본으로 지은 것만 믿습니다(체크섬은 우연한 깨짐만 막음 — 바이트코드 검증기 없음, spec-51 축 3). 받은 캐시를 배달하지 마십시오.
//
// 상한(spec-51 축 4 — 두 단계)
// - 부름마다 권한 표의 limits(단계·깊이·시간)와 단위 메모리(memory — 단위의 모든 부름과 부품 값이 나눠 씀)를 겁니다.
// - 넘으면 그 부름만 중단(VM 이 원본 파일·줄 + 콜 스택을 FAILURE 로그에)하고 위반을 하나 셉니다. 반쯤 바뀐 부품 칸은 되돌리지 않습니다.
// - 위반이 권한 표의 strikes 보다 많아지면 단위 내림: 그 단위의 훅을 더는 부르지 않습니다(부품 값·칸은 남음 — 장 쓰기·편집은 그대로).
//   reinstate 가 내림을 풀고 셈을 0 으로 돌립니다. strikes 0 은 내림 끔.
//
// 부품 값
// - 붙일 때: 0 으로 채운 자리에 컴파일러가 지은 초깃값 함수("Part::$init")를 부름(상한 없음 — 단계·부름이 없는 곧은 코드).
//   이 단위의 훅 안에서 붙이면(addComponent) 빈 값으로 짓고 컴파일러가 붙인 바로 뒤에 초깃값 함수를 부름. 다른 단위의 훅이 도는 중이면
//   초깃값 없이 빈 값으로 짓고 알립니다.
// - 칸은 굽기 등록과 같은 이름("a.b"·@old)으로 StageRegistry 칸 기술(byOffset)이 됩니다. 장에 못 적는 칸(C++ 값)은 빠짐.
//   UI 힌트 꼬리표는 아직 옮기지 않습니다.
//
// 부품 핸들(JR5b-2): getComponent·addComponent·removeComponent<T> 는 스크립트 부품(같은 단위)·빌트인 부품 모두. 핸들은 (부품 종류, Entity)
// 이고 모듈의 부품 표가 등록표 줄의 칸 주소를 들어 쓸 때마다 찾음 — 리로드(같은 줄)에도 살아남고 죽은 부품은 빈 핸들. 같은 단위의 스크립트
// 부품 줄은 load·reload 가 등록한 뒤 묶음.
// - 훅 하나가 도는 동안 단위의 저장소를 모두 잡아(SoftManager::hold) 떼기는 조회에서만 빠지고 값 소멸·옮기기는 훅 끝까지 미룸 — self·핸들이
//   가리키는 값이 그 사이 부서지지 않음. 그 사이 뗀 스크립트 부품의 onDestroy 는 VM 이 비는 훅 끝에(뗀 차례로) 부름.
// - 빌트인 부품 떼기는 그 Manager 가 곧바로 함(기본 MarkCompact 는 같은 자리에 다시 지어 주소가 그대로). SwapPop·Compact 로 등록한 빌트인은
//   훅 안에서 떼면 그 부름의 핸들 칸 자리가 옮겨질 수 있어 가둔 단위에는 쓰지 마십시오.
//
// 핫 리로드(spec-51 JR5b — YR_SCRIPT_RELOAD 빌드만, 기본은 개발 빌드)
//   u->clearSources(); u->addSource("hello.yrs", newText);
//   if (!rt.reload(u)) { … }                                                 // 실패면 옛 판이 그대로 돎(까닭은 diagnostics)
// - 살아 있는 부품 값은 새 저장소로 칸 이름대로 옮깁니다(새 칸의 @old 에 든 옛 이름도). 같은 타입은 값 그대로, int32_t·uint32_t·float
//   사이는 바꿔 옮김(언어 정의 변환 — float → 정수는 0 쪽 자름 + 포화), enum 은 이름으로, 그 밖에 타입이 바뀐 칸·없어진 이름은 새 초깃값
//   (경고 로그). 옮긴 뒤 새 판의 onReload(Entity self)를 부름 — onDestroy·onReady 는 부르지 않음. 위반 셈·내림은 0 으로.
// - 새 원본에서 빠진 부품은 죽은 부품: 값은 onDestroy 없이 부수고, 등록 줄은 남되 add·get 이 빈 것(장의 그 부품은 붙이지 못함 오류).
//   다음 리로드에 같은 이름이 돌아오면 그 줄을 다시 씀. 새로 생긴 부품은 등록.
// - 장을 놓거나 편집하는 중, 훅 안(VM 부름 중)에서는 부르지 마십시오.
//
// 수명: ScriptRuntime 이 단위·저장소·등록한 부품 기술의 맥락을 소유합니다. 등록표에서 부품을 빼는 길이 없어 실은 단위는 rt 가 지워질
// 때까지 남습니다 — rt 는 등록표·장보다 오래 살아야 합니다(SoftManager 와 같은 규칙).
//
// 스레드: 전부 tick 스레드 전용입니다.

#include "../core/yr_array.h"
#include "../core/yr_string.h"
#include "../core/yr_unique_ptr.h"
#include "yr_script_api.h"
#include "yr_script_vm.h"

#include <cstdint>

namespace yr {

    class StageRegistry;
    class SoftManager;
    class ScriptRuntime;
    struct ScriptRuntimeAccess;
    enum class Reap;

    /// 해석 단위 하나: 원본·권한·컴파일한 모듈·부품 저장소·위반 셈.
    class ScriptUnit {
    public:
        StringView name() const { return name_.view(); }
        /// 원본 하나(path 는 진단·보고 이름). load 전에만 — 뒤에 더한 것은 다음 다시 싣기(JR5b)부터.
        void addSource(StringView path, StringView text);
        /// 원본을 모두 뺌(리로드 전에 새 판을 넣을 때).
        void clearSources() { sources_.clear(); }
        /// 부품 part 의 주기(ms, NEVER 면 update 안 돎)·priority·수거 정책(spec-37 축 10 의 프로젝트 부품 표). load 전에.
        void setSchedule(StringView part, uint32_t periodMS, int priority, Reap reap);
        /// 원본 묶음(ScriptBundle 바이트 — 팩 애셋 SCRIPT)의 파일을 차례대로 원본으로 더합니다. 틀린 묶음이면 false 이고 아무것도 더하지 않음
        /// (까닭은 diagnostics). 권한 표 signers 가 있으면 그중 한 키로 서명이 맞아야 함(JR5d).
        bool addBundle(const void* data, size_t size);
        /// 기기 캐시(saveCache 가 쓴 바이트, 복사함). load 가 열쇠가 맞으면 컴파일 대신 씀. load 전에(reload 는 쓰지 않음).
        void setCache(const void* data, size_t size);
        /// 실은 모듈의 캐시 바이트(out 은 비워서 채움). 실지 않았으면 false.
        bool saveCache(Array<uint8_t>* out) const;
        /// 마지막 load 가 캐시를 썼는지.
        bool fromCache() const { return fromCache_; }

        bool loaded() const { return loaded_; }
        const Array<String>& diagnostics() const { return diags_; }
        const ScriptModule& module() const { return *module_; }
        const ScriptPermissions& permissions() const { return permissions_; }

        /// 단위 메모리(부품 값의 힙 + 부름 중 만든 값). limit 은 권한 표의 memory.
        const ScriptBudget& budget() const { return budget_; }
        /// 지금까지 센 위반(상한 넘음·null 접근).
        uint32_t strikes() const { return strikes_; }
        /// 위반이 권한 표의 strikes 를 넘어 훅을 부르지 않는 중.
        bool demoted() const { return demoted_; }
        /// 내림을 풀고 셈을 0 으로.
        void reinstate();

    private:
        friend class ScriptRuntime;
        friend struct ScriptRuntimeAccess;
        struct Source {
            String path;
            String text;
            /// 권한 표 signers 의 키로 서명이 맞은 묶음에서 옴.
            bool signedOk = false;
        };
        struct Schedule {
            String part;
            uint32_t periodMS = 0;
            int priority = 0;
            Reap reap;
        };
        struct Store;
        /// 훅 안에서 뗀 스크립트 부품의 onDestroy(훅 끝에 부름).
        struct Pending;

        ScriptUnit(ScriptRuntime* runtime, StringView name, const ScriptPermissions& permissions);
        /// 부름 하나의 끝: 위반이면 셈, 넘으면 내림.
        void settle(ScriptStatus status);

        ScriptRuntime* runtime_ = nullptr;
        String name_;
        ScriptPermissions permissions_;
        Array<Source> sources_;
        Array<Schedule> schedules_;
        Array<String> diags_;
        UniquePtr<ScriptModule> module_;
        ScriptBudget budget_;
        uint32_t strikes_ = 0;
        bool demoted_ = false;
        bool loaded_ = false;
        bool fromCache_ = false;
        Array<uint8_t> cache_;
        /// 실은 모듈의 캐시 열쇠(saveCache 가 씀).
        uint64_t cacheKey_ = 0;
        Array<UniquePtr<Pending>> pending_;
        /// update 한 번 동안 단위의 저장소를 잡아 둔 저장소(그 tickAll 의 tickBegin~tickEnd — spec-57 JO1). 없으면 nullptr.
        Store* batch_ = nullptr;
        /// 그 동안 잡은 저장소(이어진 포인터 — 훅마다 미룬 일을 볼 때 Store 를 거치지 않게).
        Array<SoftManager*> batchStores_;
        /// 끝에(먼저 지워짐 — 저장소 소멸이 모듈·셈을 씀). 죽은 부품의 줄(저장소 없음)도 등록표 맥락이라 남음.
        Array<UniquePtr<Store>> stores_;
    };

    /// 팩에서 실을 해석 단위 하나(ScriptRuntime::loadPackUnits — 이름과 권한은 앱이 줌).
    struct ScriptPackUnit {
        /// 단위 이름(프로젝트 "units" 의 이름 — 팩 자리는 그 ASCII 소문자).
        StringView name;
        /// 권한 표(복사해 씀 — 부르는 동안만 살아 있으면 됨).
        const ScriptPermissions* permissions = nullptr;
    };

    /// VM 하나와 단위들. 엔진 API(모듈 표)와 등록표를 묶습니다.
    class ScriptRuntime {
    public:
        /// modules 는 엔진 API 모듈 표(보통 scriptApiModules), stackBytes 는 VM 스택(넘으면 그 부름 STACK_LIMIT).
        ScriptRuntime(StageRegistry& registry, const ScriptApiModule* const* modules, uint32_t count, uint32_t stackBytes = 256u * 1024u);
        ~ScriptRuntime();
        ScriptRuntime(const ScriptRuntime&) = delete;
        ScriptRuntime& operator=(const ScriptRuntime&) = delete;

        /// 빈 단위(이름은 진단에만 — 겹쳐도 됨). 소유는 rt.
        ScriptUnit* addUnit(StringView name, const ScriptPermissions& permissions);
        /// 원본을 컴파일하고 부품을 등록합니다. 컴파일 오류·부품 이름 겹침(등록표에 이미 있음)이면 false 이고 아무것도 등록하지 않습니다
        /// (까닭은 unit->diagnostics()). 이미 실은 단위면 false.
        bool load(ScriptUnit* unit);
        /// 붙인 팩의 해석 단위들을 싣습니다(위 「팩 도움 함수」). cacheDir 은 끝에 / 가 붙은 폴더(빈 글이면 캐시 없이). 실은 단위 수.
        uint32_t loadPackUnits(const ScriptPackUnit* units, uint32_t count, StringView cacheDir = StringView());
#if YR_SCRIPT_RELOAD
        /// 실은 단위를 지금 원본으로 다시 싣습니다(위 「핫 리로드」). 컴파일 오류·남의 부품 이름과 겹침이면 false 이고 옛 판이 그대로.
        bool reload(ScriptUnit* unit);
#endif

        const ScriptApi& api() const { return api_; }
        ScriptVm& vm() { return vm_; }
        uint32_t unitCount() const { return uint32_t(units_.size()); }
        ScriptUnit* unitAt(uint32_t i) const { return units_[i].get(); }

    private:
        friend class ScriptUnit;
        friend struct ScriptRuntimeAccess;
        /// 싣기·다시 싣기의 한 길.
        bool install(ScriptUnit* unit, bool reloading);
        StageRegistry* registry_ = nullptr;
        ScriptApi api_;
        ScriptVm vm_;
        Array<UniquePtr<ScriptUnit>> units_;
        /// 지금 훅을 부르는 단위(VM 이 비면 nullptr).
        ScriptUnit* running_ = nullptr;
    };
}

#endif // YR_SCRIPT_RUNTIME_H_
