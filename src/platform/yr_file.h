#ifndef YR_FILE_H_
#define YR_FILE_H_

// asset 읽기. 저장소의 assets/ 를 세 플랫폼이 같은 상대 경로로 봅니다.
//   PC       빌드 때 실행 파일 옆 assets/ 로 복사
//   web      빌드 때 --preload-file 로 가상 파일 시스템 /assets 에 실음
//   android  APK 의 assets (gradle 이 저장소 assets/ 를 넣음)
// 경로는 assets/ 아래의 상대 경로, 구분자는 '/', UTF-8 입니다. 예: "audio/bgm.ogg"
//
// 길은 둘입니다.
//   낱개 파일  readAsset(path)·AssetStream::open(path). assets/ 아래 파일을 그대로 읽습니다.
//   팩         readAsset(type, path)·AssetStream::open(type, path). 붙여 둔 애셋 팩(.yrpack, core/yr_pack_format.h)을
//              붙인 순서대로 찾습니다. 식별자는 (타입, 가상 경로)이고 가상 경로는 ASCII 소문자로 접어 찾습니다.
//              팩을 붙이는 것은 attachAssetPack 으로 명시적으로 합니다(엔진이 알아서 찾아 붙이지 않음). 붙인 팩은 떼지 않습니다.
//
// 실패의 이유는 lastAssetReason() 으로 묻습니다(부른 스레드의 마지막 읽기·열기·붙이기). 0 바이트 애셋도 빈 벡터이므로
// 빈 벡터를 받았을 때 실패인지는 이유로 가립니다.
// 모든 함수는 아무 스레드에서나 불러도 됩니다. AssetStream 하나를 여러 스레드가 함께 쓰는 것은 안 됩니다.
//
// 구현은 플랫폼별 낱개 파일(yr_file_std.cpp: PC, web / yr_file_mobile.cpp: android)과 공통(yr_file.cpp: 팩·스트림)입니다.

#include <cstddef>
#include <cstdint>
#include <vector>
#include "../core/yr_unique.h"
#include "../core/yr_pack_format.h"

namespace yr {

    /// 읽기·열기·붙이기가 실패한 이유.
    enum class AssetReason : uint32_t {
        /// 실패하지 않음.
        NONE,
        /// 낱개 파일이 없거나, 붙인 팩 어디에도 그 (타입, 경로)가 없음.
        NOT_FOUND,
        /// 파일을 열거나 읽다가 실패(잘림 포함).
        IO,
        /// 팩이 아니거나 판이 다르거나 표가 맞지 않음(attachAssetPack).
        BAD_PACK,
        /// 영역을 풀지 못함(압축 데이터가 깨짐).
        DECOMPRESS,
        /// 압축 영역에 있는 애셋을 조금씩 읽으려 함. 조금씩 읽을 애셋은 압축 안 함(NONE) 영역에 구워야 합니다.
        COMPRESSED_REGION,
        /// 크기가 이 플랫폼의 주소 공간(size_t)을 넘음.
        TOO_LARGE,
    };

    /// 부른 스레드에서 마지막으로 한 readAsset·AssetStream::open·attachAssetPack 의 이유. 성공했으면 NONE.
    AssetReason lastAssetReason();

    /// asset 하나를 통째로 읽습니다(낱개 파일). 실패하면 빈 벡터.
    std::vector<uint8_t> readAsset(const char* path);
    /// 붙인 팩에서 (type, path) 를 찾아 통째로 읽습니다. 압축 영역이면 영역을 풀어 꺼냅니다. 실패하면 빈 벡터.
    std::vector<uint8_t> readAsset(AssetType type, const char* path);

    /// assets/ 아래 팩 파일(path 는 낱개 파일 경로)을 붙입니다. 머리와 표를 읽어 검사하고, 영역은 읽을 때마다 파일에서 꺼냅니다.
    /// 먼저 붙인 팩이 먼저 찾아집니다. 실패하면 false(붙이지 않음).
    bool attachAssetPack(const char* path);
    /// 메모리의 팩(아말가메이티드: yr_add_pack(... EMBED) 의 배열)을 붙입니다. 복사하지 않으므로 data 는 프로그램 끝까지 살아 있어야 합니다.
    bool attachAssetPack(const void* data, size_t size);

    /// asset 을 조금씩 읽는 핸들. 이동만 되고 소멸하면 닫힙니다.
    class AssetStream : public Unique<AssetStream, void*> {
        friend Unique;
    public:
        static constexpr void* NONE = nullptr;

        AssetStream() = default;
        /// 낱개 파일을 엽니다. 실패하면 빈 핸들(operator bool 이 false).
        static AssetStream open(const char* path);
        /// 붙인 팩에서 (type, path) 를 찾아 그 애셋의 바이트만 보이는 창으로 엽니다. 압축 영역에 있으면 실패(COMPRESSED_REGION).
        static AssetStream open(AssetType type, const char* path);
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
