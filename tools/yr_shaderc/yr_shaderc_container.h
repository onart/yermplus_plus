#ifndef YR_SHADERC_CONTAINER_H_
#define YR_SHADERC_CONTAINER_H_

// 컨테이너(.yrsh) 바이트를 짓고, 임베드 헤더·depfile 과 함께 씁니다.
// 쓰기는 임시 파일에 쓴 뒤 이름을 바꿉니다. 실패하면 산출물을 지웁니다(낡은 산출물이 남아 조용히 쓰이지 않게).

#include <cstdint>
#include <string>
#include <vector>

#include "yr_shaderc_layout.h"
#include "yr_shaderc_targets.h"

namespace yrsc {

    /// inputAttachmentMask 가 0 이면 입력 첨부 없음(세트 번호는 0 으로 적음).
    std::vector<uint8_t> buildContainer(const Layout& layout, const TargetBlobs& blobs, uint64_t contentHash, uint32_t inputAttachmentSet,
                                        uint32_t inputAttachmentMask, uint32_t flags);

    /// 임베드 헤더 텍스트. symbol[] 은 extern 선언만(바이트는 makeEmbedSource 의 .cpp), symbol_size 와 앞 32 바이트 사본 symbol_head[] 는
    /// inline constexpr 입니다(spec-22 — 넣는 번역 단위마다 바이트를 다시 읽지 않게).
    std::string makeEmbedHeader(const std::vector<uint8_t>& bytes, const std::string& symbol, const std::string& sourceName);
    /// 임베드 바이트 .cpp 텍스트(symbol[] 의 정의). 빌드 폴더마다 한 번 컴파일됩니다(<묶음>_embed 정적 라이브러리).
    std::string makeEmbedSource(const std::vector<uint8_t>& bytes, const std::string& symbol, const std::string& sourceName);

    /// Makefile 꼴 depfile 텍스트("출력: 입력 ...").
    std::string makeDepfile(const std::string& output, const std::vector<std::string>& dependencies);

    bool writeFileAtomic(const std::string& path, const void* data, size_t size);
    void removeFile(const std::string& path);

    /// 외부 라이브러리(Release 의 SPIRV-Cross 등)가 메시지 없이 abort 해도 산출물을 지우고 1 로 끝나게 합니다.
    /// 지울 파일들을 등록하고 SIGABRT 처리기를 겁니다. 빈 경로는 건너뜁니다.
    void armAbortCleanup(const std::vector<std::string>& outputs);
    /// 지금 하는 일(예: "basic.frag → GLSL 460"). 중단되면 처리기가 이것을 출력합니다.
    void setAbortContext(const std::string& context);

    /// 컨테이너 내용을 사람이 읽게 출력합니다(--info). 형식이 틀리면 false.
    bool printContainer(const std::string& path);
    /// 블롭 하나를 꺼내 파일로 씁니다(--extract). 없으면 false.
    bool extractBlob(const std::string& path, yr::ShaderTarget target, const std::string& outPath);
}

#endif
