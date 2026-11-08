#ifndef YR_FILE_INTERNAL_H_
#define YR_FILE_INTERNAL_H_

// 파일 읽기의 내부 헤더. 플랫폼 구현(yr_file_std.cpp·yr_file_mobile.cpp)이 낱개 파일 원시 동작을 내고,
// 공통 구현(yr_file.cpp)이 그 위에 AssetStream·팩을 얹습니다.
#ifndef YR_INTERNAL
#   error "yr_file_internal.h 는 엔진 내부 헤더입니다. 응용단에서는 yr_file.h 만 include 하십시오."
#endif

#include "yr_file.h"

namespace yr::detail {

    /// 부른 스레드의 lastAssetReason 을 정합니다.
    void setAssetReason(AssetReason r);

    /// assets/ 아래 낱개 파일을 시크할 수 있게 엽니다. 실패하면 nullptr(로그를 남김, 이유는 부른 쪽이 정함).
    void* openAssetFile(const char* path);
    /// 지금 자리에서 최대 n 바이트를 읽고 읽은 수를 돌려줍니다.
    size_t readAssetFile(void* file, void* dst, size_t n);
    /// 처음부터 offset 자리로 옮깁니다. 0 ≤ offset ≤ 크기 는 부른 쪽이 지킵니다.
    bool seekAssetFile(void* file, int64_t offset);
    int64_t assetFileSize(void* file);
    void closeAssetFile(void* file);
}

#endif // YR_FILE_INTERNAL_H_
