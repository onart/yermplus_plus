#ifndef YR_SCRIPT_BUNDLE_H_
#define YR_SCRIPT_BUNDLE_H_

// 해석 단위 하나의 원본 묶음(spec-51 JR5c). 팩 애셋 SCRIPT(.yrscript)의 바이트이고, 서버에서 받은 원본도 같은 꼴로 넘기면 됩니다.
// ScriptUnit::addBundle 이 읽어 원본으로 넣고, 툴의 내보내기(Export)가 프로젝트의 해석 단위 폴더 .yrs 로 씁니다.
//
// 리틀 엔디언 고정, 틈 없음:
//   u32 magic 'YRSS' · u32 version · u32 fileCount · u32 signatureSize
//   파일마다: u32 pathLength · u32 textLength · 경로 바이트 · 글 바이트(UTF-8, NUL 없음)
//   서명 바이트 × signatureSize(JR5d — 그 앞 바이트 모두에 검. 지금은 0 바이트만 씀)
// 읽기는 끝까지 정확히 맞아야 하고(남는 바이트 없음), 경로는 비지 않고 NUL 이 없으며 겹치지 않아야 합니다.

#include "../core/yr_array.h"
#include "../core/yr_string.h"

#include <cstddef>
#include <cstdint>

namespace yr {

    class ScriptBundle {
    public:
        /// 'YRSS'(리틀 엔디언으로 읽은 값).
        static constexpr uint32_t MAGIC = 0x53535259u;
        static constexpr uint32_t VERSION = 1;

        /// 원본 하나를 더합니다(차례 그대로 — 원본 해시가 차례를 봄).
        void add(StringView path, StringView text);
        void clear() { files_.clear(); }

        uint32_t fileCount() const { return uint32_t(files_.size()); }
        StringView path(uint32_t i) const { return files_[i].path.view(); }
        StringView text(uint32_t i) const { return files_[i].text.view(); }

        /// 바이트로 씁니다(out 은 비워서 채움, 서명 칸 0).
        void write(Array<uint8_t>* out) const;
        /// 바이트를 읽습니다. 틀리면 false 이고 내용은 빈 채(까닭은 error, nullptr 이면 안 적음).
        bool read(const void* data, size_t size, String* error = nullptr);

    private:
        struct File {
            String path;
            String text;
        };
        Array<File> files_;
    };
}

#endif // YR_SCRIPT_BUNDLE_H_
