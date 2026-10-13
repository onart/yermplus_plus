#ifndef YR_FILE_H_
#define YR_FILE_H_

// asset 읽기. 저장소의 assets/ 를 세 플랫폼이 같은 상대 경로로 봅니다.
//   PC       빌드 때 실행 파일 옆 assets/ 로 복사
//   web      빌드 때 --preload-file 로 가상 파일 시스템 /assets 에 실음
//   android  APK 의 assets (gradle 이 저장소 assets/ 를 넣음)
// 경로는 assets/ 아래의 상대 경로, 구분자는 '/', UTF-8 입니다. 예: "audio/bgm.ogg"
//
// 구현은 플랫폼별입니다. yr_file_std.cpp(PC, web), yr_file_mobile.cpp(android).

#include <cstddef>
#include <cstdint>
#include <vector>
#include "../core/yr_unique.h"

namespace yr {

    /// asset 하나를 통째로 읽습니다. 실패하면 빈 벡터.
    std::vector<uint8_t> readAsset(const char* path);

    /// asset 을 조금씩 읽는 핸들. 이동만 되고 소멸하면 닫힙니다.
    class AssetStream : public Unique<AssetStream, void*> {
        friend Unique;
    public:
        static constexpr void* NONE = nullptr;

        AssetStream() = default;
        /// 실패하면 빈 핸들(operator bool 이 false).
        static AssetStream open(const char* path);
        /// 최대 n 바이트를 읽고 읽은 바이트 수를 돌려줍니다. 끝에 닿으면 n 보다 작습니다.
        size_t read(void* dst, size_t n);
        /// 처음부터 offset 바이트 위치로 옮깁니다. 범위 밖이면 false.
        bool seek(int64_t offset);
        int64_t tell() const;
        int64_t size() const;
    private:
        explicit AssetStream(void* h) : Unique(h) {}
        void disposeValue();
    };
}

#endif // YR_FILE_H_
