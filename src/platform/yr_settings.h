#ifndef YR_SETTINGS_H_
#define YR_SETTINGS_H_

// 앱 설정 저장소(spec-55 ST2, 앱 요청 E11). 작은 키-값을 storageFolder(SETTINGS)/<이름>.json 에 남깁니다(아래층 yr_storage.h).
//
//   Settings s;                              // "settings" — 이름을 주면 여러 파일(Settings fav("favorites"))
//   int64_t mode = s.getInt("view.mode", 0); // 없거나 꼴이 다르면 기본값
//   s.setStringList("favorites", list);
//   s.save();                                // 바뀐 것이 없으면 쓰지 않음
//
// 키: 글. `.` 묶음은 관례일 뿐 저장은 평평합니다. 값: 정수(int64)·실수(double)·참거짓·글·글 목록. 더 복잡한 꼴은 아래층 파일 쓰기로.
// 읽기: 꼴이 다르면 기본값. 다만 getDouble 은 정수 값도 실수로 받습니다(JSON 에 1 로 남은 값). getInt 는 실수 값이면 기본값.
// 파일: JSON 한 객체, 키 차례(바이트 비교)로 정렬하고 2 칸 들여 씀 — 같은 내용이면 같은 바이트. 원자적 쓰기(writeFileAtomic).
// 쓰기 때: set 은 메모리 + 바뀜 표시만. 파일은 save() 와 수명 이벤트 자동(android onPause, web 탭 숨김·pagehide, 엔진 끝 — PC 창 닫기 포함)
//   과 소멸 때. 살아 있는 저장소는 모두 자동 저장에 들고(만들 때 들고 소멸 때 빠짐), 자동 저장 뒤 web 은 flushStorage 로 IndexedDB 까지 내림.
// 스레드: 저장소 하나 = 뮤텍스 하나(아무 스레드에서 get·set·save). 쓰기는 직렬화 바이트를 만든 뒤 잠금 밖에서 파일로(그동안 get·set 가능),
//   save 끼리는 차례로(늦게 부른 쪽 내용이 남음).
// 깨진 파일: JSON 이 아니거나 객체가 아니면 비운 채 시작하고 원래 바이트를 <이름>.json.bad 로 옮겨 둡니다(경고, 실패 아님 — hadBadFile()).
// 만드는 때: 앱 start 뒤(web 은 IDBFS 첫 읽기가 끝난 뒤에 start 가 불림). 전역 정적 객체로 두지 마십시오.

#include "../core/yr_array.h"
#include "../core/yr_json.h"
#include "../core/yr_mutex.h"
#include "../core/yr_string.h"

#include <cstdint>

namespace yr {

    class Settings {
    public:
        /// storageFolder(SETTINGS)/<name>.json 을 읽습니다. name 은 비지 않고 / · \ 가 없어야 함(아니면 "settings").
        explicit Settings(const char* name = "settings");
        /// 자동 저장에서 빠진 뒤, 바뀐 것이 있으면 씁니다.
        ~Settings();
        Settings(const Settings&) = delete;
        Settings& operator=(const Settings&) = delete;

        int64_t getInt(const char* key, int64_t def) const;
        double getDouble(const char* key, double def) const;
        bool getBool(const char* key, bool def) const;
        /// 글이 아니면 def 의 복사.
        String getString(const char* key, const char* def) const;
        /// 글 목록이 아니면(원소 하나라도 글이 아니어도) 빈 배열.
        Array<String> getStringList(const char* key) const;

        /// 같은 값이면 바뀜 표시를 하지 않습니다.
        void setInt(const char* key, int64_t v);
        void setDouble(const char* key, double v);
        void setBool(const char* key, bool v);
        void setString(const char* key, StringView v);
        void setStringList(const char* key, const Array<String>& v);
        bool has(const char* key) const;
        /// 있었으면 지우고 true.
        bool remove(const char* key);

        /// 바뀐 것이 있으면 씁니다. 썼거나 쓸 것이 없으면 true, 쓰기 실패면 false(바뀜 표시는 남아 다음에 다시).
        bool save();
        /// 아직 쓰지 않은 바뀜이 있는가.
        bool dirty() const;
        /// 열 때 깨진 파일을 .bad 로 옮겼는가.
        bool hadBadFile() const noexcept { return badFile_; }
        /// 파일 경로(storageFolder 를 못 정했으면 빈 글 — 그때는 메모리에만 있음).
        const String& path() const noexcept { return path_; }

    private:
        mutable Mutex lock_;
        Mutex saveLock_;
        Json values_;
        String path_;
        bool dirty_ = false;
        bool badFile_ = false;
    };
}

#endif
