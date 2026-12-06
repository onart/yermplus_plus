#ifndef YR_UPDATE_PROFILE_H_
#define YR_UPDATE_PROFILE_H_

// ECS update 프로파일(spec-45 V, 2026-12-06 사용자). 묻는 곳은 Context::updateProfile(yr_app.h — 이 헤더를 포함해 씀).
//
//   재는 단위    컴포넌트 Manager<T, 주기, 우선순위, 수거, atomic> 하나(yr_generic_update.h). 한 tick 안에서 그 Manager 의 tickAll 을 돈
//               벽시계 시간을 모두 더합니다(주기 Manager 가 따라잡기로 여러 번 돌면 그 합, 안 돌면 0). Manager 가 아닌 Updatee 는 재지 않고,
//               풀에 넘긴 일은 넘기는 시간만 듭니다(tickAll 은 tick 스레드에서 차례로 돎).
//   평균         tick 마다 지수 이동평균(EMA, α = 2/(N+1), N 기본 60 tick — Context::setUpdateProfileSpan). 안 돈 tick 은 0 으로 넣습니다
//               (time = tick 하나에 든 몫). 돈 tick 만의 EMA 는 runTime. 튀는 값 peak 는 1 초 칸 두 개(지금·지난)의 최대(최근 1~2 초).
//               값은 타입별 기록(엔진이 끝까지 듦)에 있어 Manager 가 비어 사라져도 남습니다.
//   수           묻는 순간의 Manager::stats() — live(수거 전 죽은 것 포함 — 실제로 update 비용을 내는 수)·slots·tombs. Manager 가 없으면 0.
//   이름         부품 등록 이름(StageRegistry::registerPart — JI 스크립트 부품 포함, typeId<T> 로 앎) → 없으면 컴파일러가 주는 T 이름.
//   켜고 끄기    빌드 스위치 CMake YERM_UPDATE_PROFILE(AUTO = Debug 켬·Release 끔 | ON | OFF) → YR_UPDATE_PROFILE 1·0. 끄면 재는 코드가
//               없고 질의는 BUILD_OFF. 빌드에 들면 실행 중 스위치 Context::setUpdateProfile(bool), 첫 값 켬. 끈 동안은 재지 않고(DISABLED),
//               다시 켜면 값을 비우고 새로 쌓습니다.
//   시계         TimePoint::now()(yr_time.h — win QPC, android clock_gettime, 웹 performance.now()). tick·Manager 마다 두 번.

#include "yr_engine_dll.h"
#include "yr_array.h"
#include "yr_string.h"
#include "yr_time.h"

#include <cstddef>
#include <cstdint>

#ifndef YR_UPDATE_PROFILE
#   ifdef NDEBUG
#       define YR_UPDATE_PROFILE 0
#   else
#       define YR_UPDATE_PROFILE 1
#   endif
#endif

namespace yr {

    /// 정렬 기준. 모두 내림차순(같으면 기록 순 — 처음 Manager 가 생긴 순).
    enum class UpdateProfileSort : uint8_t {
        TIME,             // time(tick 하나에 든 몫)
        COUNT,            // live
        TIME_PER_COUNT,   // time / live(live 0 이면 time 그대로)
    };

    /// 질의가 비어 있는 까닭.
    enum class UpdateProfileReason : uint8_t {
        NONE,
        BUILD_OFF,   // YR_UPDATE_PROFILE 0
        DISABLED,    // Context::setUpdateProfile(false)
    };

    /// 한 줄 = Manager 타입 하나.
    struct UpdateProfileEntry {
        /// 등록 이름 → 타입 이름. 다음 질의·부품 등록 전까지 유효합니다.
        const char* name = "";
        /// 0 = 프레임당, NEVER(~0u) = update 없음(수만 있음).
        uint32_t periodMS = 0;
        int priority = 0;
        /// EMA, tick 하나에 든 시간(안 돈 tick 은 0 으로 넣음).
        Duration time{};
        /// EMA, 돈 tick 만.
        Duration runTime{};
        /// 최근 1~2 초 tick 합의 최대.
        Duration peak{};
        /// EMA, tick 하나에 돈 횟수(프레임당 Manager 는 1, 주기 Manager 는 주기에 따라).
        float runsPerTick = 0;
        size_t live = 0, slots = 0, tombs = 0;
    };

    struct UpdateProfile {
        UpdateProfileReason reason = UpdateProfileReason::NONE;
        /// 내림차순. reason 이 NONE 이 아니면 비어 있습니다.
        Array<UpdateProfileEntry> entries;
    };

    namespace detail {
        /// Manager 타입 하나의 기록(엔진이 듦 — yr_generic_update.cpp). tick 스레드에서만.
        struct UpdateProfileRecord {
            String key;          // Manager 타입의 서명(같은 Manager 는 모듈을 넘어 같은 기록 — 동적 꼴의 다시 올리기)
            String typeName;     // T 이름(서명에서 뽑음)
            size_t typeId = 0;   // typeId<T>() — 등록 이름을 찾는 열쇠
            uint32_t periodMS = 0;
            int priority = 0;
            /// Manager::stats() 를 out[0..2] = live·slots·tombs 로. 모듈을 내리면 nullptr(그때 수는 0).
            void (*stats)(size_t* out) = nullptr;
            // 이번 tick 에 쌓는 것(Ticker 가 더함)
            int64_t acc = 0;
            uint32_t runs = 0;
            // 접은 것(foldUpdateProfile)
            bool seeded = false, runSeeded = false;
            double time = 0, runTime = 0, runsPerTick = 0;
            int64_t peakCur = 0, peakPrev = 0;
        };

        /// 실행 중 스위치(첫 값 켬). Ticker 가 tick 마다 읽습니다. 바꾸기는 Context::setUpdateProfile.
        YR_ENGINE_DATA extern bool updateProfileOn;

        /// 기록을 찾거나 만듭니다(key 로). 이미 있으면 stats 만 새로 겁니다(모듈 다시 올리기). sig 는 typeNameSig<T>() 의 결과.
        UpdateProfileRecord* registerUpdateProfile(const char* key, const char* sig, size_t typeId, uint32_t periodMS, int priority,
                                                   void (*stats)(size_t* out));
        /// 부품 등록 이름(StageRegistry::registerPart 가 부름). 같은 typeId 는 나중 것으로 바뀝니다.
        void nameUpdateProfile(size_t typeId, const char* name);
        /// tick 끝에 한 번(Context::tick). now 는 아무 기준의 단조 시각(엔진은 시작 시각부터, 시험은 가짜 시계).
        void foldUpdateProfile(Duration now);
        /// 모든 기록의 쌓은 값·접은 값을 비웁니다(다시 켤 때).
        void resetUpdateProfile();
        /// EMA 의 N(tick). 1 이상.
        void setUpdateProfileSpan(uint32_t ticks);
        /// 기록 목록(등록 순)·등록 이름 찾기 — 질의(yr_update_profile.cpp)가 씀.
        const Array<UpdateProfileRecord*>& updateProfileRecords();
        const char* updateProfileName(size_t typeId);
        /// 종료 때 기록을 놓고 스위치를 끕니다(ManagerManager::finalize 가 부름). 뒤로 다시 켜지 마십시오(Manager 가 든 기록 주소가 놓임).
        void finalizeUpdateProfile();

        /// T 이름을 품은 컴파일러 서명. 엔진이 등록 때 T 이름만 뽑아 복사합니다(RTTI 없이 읽히는 이름).
        template<class T> const char* typeNameSig() {
#if defined(_MSC_VER) && !defined(__clang__)
            return __FUNCSIG__;
#else
            return __PRETTY_FUNCTION__;
#endif
        }
    }
}

#endif // YR_UPDATE_PROFILE_H_
