#ifndef YR_STORAGE_H_
#define YR_STORAGE_H_

// 앱이 쓸 수 있는 폴더와 원자적 파일 쓰기(spec-55 ST1, 앱 요청 E11). 애셋 읽기(yr_file.h)와 따로, 앱이 만든 것을 남기는 자리입니다.
//
// 갈래 셋(StorageKind) — storageFolder 는 끝에 / 가 붙은 절대 경로(구분자는 모든 플랫폼에서 /)이고 처음 부를 때 폴더를 만듭니다.
//   SETTINGS  작은 설정(백업 대상). DATA 사용자 산출. CACHE 지워져도 되는 것(바이트코드 캐시 등).
//   PC(windows)  %APPDATA%/<앱>/settings/ · %APPDATA%/<앱>/data/ · %LOCALAPPDATA%/<앱>/cache/
//   PC(linux)    $XDG_CONFIG_HOME(~/.config)/<앱>/ · $XDG_DATA_HOME(~/.local/share)/<앱>/ · $XDG_CACHE_HOME(~/.cache)/<앱>/
//   android      internalDataPath/settings/ · internalDataPath/data/ · getCacheDir()/(JNI)
//   web          /yr_data/settings/ · /yr_data/data/ · /yr_cache/ (IDBFS — 새로 고침 뒤에도 남음)
//   <앱> 은 컴파일 정의 YR_APP_ID(yr_add_app 이 앱 이름으로 넣음), 없으면 실행 파일 이름(확장자 뺌 — 내보낸 게임 exe 는 프로젝트 이름).
//   exe 옆은 쓰지 않습니다(쓰기 막힌 자리일 수 있음).
//   개발 빌드(NDEBUG 아님)에서 환경 변수 YR_STORAGE_ROOT 가 있으면 모든 플랫폼에서 그 아래 settings/·data/·cache/ 를 씁니다(시험이 진짜
//   사용자 폴더를 더럽히지 않게). Release 는 무시합니다.
//
// 쓰기: writeFileAtomic 은 같은 폴더 임시 파일(<경로>.tmp<n>)에 다 쓰고 flush·디스크 내림 뒤 바꿔 치기(windows 는 POSIX 의미 이름 바꾸기 —
//   열린 대상도 바뀜, 안 받는 파일 시스템만 MoveFileExW; POSIX rename) — 쓰다 죽어도 옛 파일이 남습니다. windows 에서 바깥 프로세스(실시간
//   검사기)가 대상을 지우기 공유 없이 쥐고 있으면 약 1 초까지 다시 해 보고, 그래도 안 되면 false(옛 파일 그대로). 실패면 임시 파일을 지우고 false. 아무 스레드에서 부르되 같은 경로를 동시에 쓰면 나중에
//   바꿔 친 쪽이 남습니다.
// web: 엔진 시작 때 IDBFS 를 붙이고 IndexedDB 에서 한 번 읽은 뒤(비동기) 앱 start 를 부릅니다 — 앱은 기다릴 것이 없습니다. 쓴 것은
//   flushStorage() 로 IndexedDB 에 내립니다(비동기, 겹치면 끝난 뒤 한 번 더). PC·android 는 쓰면 바로 남으므로 flushStorage 는 할 일이 없습니다.

#include "../core/yr_string.h"
#include "../core/yr_array.h"

#include <cstddef>
#include <cstdint>

namespace yr {

    /// 앱 쓰기 폴더의 갈래.
    enum class StorageKind : uint8_t { SETTINGS, DATA, CACHE };

    /// 갈래의 폴더(끝에 /). 처음 부를 때 정하고 만듭니다(이후 바뀌지 않음, 아무 스레드). 정할 수 없거나 만들지 못하면 빈 글.
    const String& storageFolder(StorageKind kind);

    /// path 에 data 를 원자적으로 씁니다(위 머리말). size 0 이면 빈 파일. 성공이면 true.
    bool writeFileAtomic(const char* path, const void* data, size_t size);
    /// path 를 통째로 읽습니다. 없거나 못 읽으면 false(out 은 비움).
    bool readFile(const char* path, Array<uint8_t>* out);
    /// path 를 지웁니다. 지웠거나 원래 없으면 true.
    bool removeFile(const char* path);

    /// 저장소를 쓸 준비가 됐는가(web 은 첫 IDBFS 읽기가 끝났을 때, 다른 플랫폼은 늘 true). 앱 start 는 준비된 뒤에 불리므로 확인용.
    bool storageReady();
    /// web: 쓴 것을 IndexedDB 로 내리기를 주문(비동기). 다른 플랫폼은 할 일 없이 true. 준비 전이면 false.
    bool flushStorage();

    namespace detail {
        /// 시험용 걸이: writeFileAtomic 이 임시 파일을 다 쓴 뒤 바꿔 치기 직전에 부름. false 면 바꿔 치지 않고 임시 파일을 남긴 채 false
        /// (쓰다 죽는 것 흉내). nullptr 이면 걸지 않음.
        extern bool (*storageBeforeReplace)(const char* tmpPath, const char* path);
        /// 엔진 시작 순서(yr_app_main.cpp): 저장소 준비가 끝나면 ready 를 부름. web 은 IDBFS 를 붙이고 첫 읽기 뒤(나중 프레임), 다른
        /// 플랫폼은 그 자리에서 바로.
        void prepareStorage(void (*ready)());
        /// android: 진입(android_main)이 앱 glue(android_app*)를 줌 — 폴더 자리(internalDataPath·getCacheDir)를 여기서 얻음(창 층에 기대지 않게).
        void setStorageAndroidApp(void* app);
        /// 수명 이벤트 자동 저장 목록(Settings 가 씀, spec-55 ST2): 들기·빠지기. 빠지기는 돌고 있는 자동 저장이 끝날 때까지 기다림.
        void addStorageSaver(void* who, void (*save)(void* who));
        void removeStorageSaver(void* who);
        /// 수명 이벤트(android onPause·SAVE_STATE, web 탭 숨김·pagehide, 엔진 끝): 든 것을 모두 save 한 뒤 flushStorage.
        void storageLifecycleSave();
        /// web: flushStorage 로 주문한 IndexedDB 내리기가 아직 도는가(시험이 끝나기 전 기다림, gpu 블록 storage). 다른 플랫폼은 false.
        bool storageFlushBusy();
    }
}

#endif
