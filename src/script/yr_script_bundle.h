#ifndef YR_SCRIPT_BUNDLE_H_
#define YR_SCRIPT_BUNDLE_H_

// 해석 단위 하나의 원본 묶음(spec-51 JR5c). 팩 애셋 SCRIPT(.yrscript)의 바이트이고, 서버에서 받은 원본도 같은 꼴로 넘기면 됩니다.
// ScriptUnit::addBundle 이 읽어 원본으로 넣고, 툴의 내보내기(Export)가 프로젝트의 해석 단위 폴더 .yrs 로 씁니다.
//
// 리틀 엔디언 고정, 틈 없음:
//   u32 magic 'YRSS' · u32 version · u32 fileCount · u32 signatureSize
//   파일마다: u32 pathLength · u32 textLength · 경로 바이트 · 글 바이트(UTF-8, NUL 없음)
//   서명 바이트 × signatureSize(0 또는 64)
// 읽기는 끝까지 정확히 맞아야 하고(남는 바이트 없음), 경로는 비지 않고 NUL 이 없으며 겹치지 않아야 합니다.
//
// 서명(JR5d): Ed25519(Monocypher), 서명 바이트를 뺀 앞부분 모두(머리의 signatureSize = 64 포함)에 겁니다. 꼴이 하나로 정해져 있어
// 읽은 파일들을 다시 쓰면 받은 바이트와 같으므로 verify 는 다시 써서 맞춰 봅니다. 공개 키는 앱이 ScriptPermissions::signers 로 주고,
// 비밀 키 씨앗은 tools/yr_scripting --keygen 이 만들어 툴 설정 "scriptKey" 로 Export 가 씁니다(저장소에 넣지 않음).

#include "../core/yr_array.h"
#include "../core/yr_string.h"

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace yr {

    /// Ed25519 공개 키(원본 묶음 서명 — ScriptBundle::verify, ScriptPermissions::signers, spec-51 JR5d).
    struct ScriptKey {
        uint8_t bytes[32] = {};
        bool operator==(const ScriptKey& o) const { return std::memcmp(bytes, o.bytes, sizeof(bytes)) == 0; }
    };

    class ScriptBundle {
    public:
        /// 'YRSS'(리틀 엔디언으로 읽은 값).
        static constexpr uint32_t MAGIC = 0x53535259u;
        static constexpr uint32_t VERSION = 1;
        /// Ed25519 서명 바이트 수.
        static constexpr uint32_t SIGNATURE_SIZE = 64;
        /// 비밀 키 씨앗 바이트 수.
        static constexpr uint32_t SEED_SIZE = 32;

        /// 원본 하나를 더합니다(차례 그대로 — 원본 해시가 차례를 봄).
        /// 더하거나 비우면 서명이 빠짐(다시 sign).
        void add(StringView path, StringView text);
        void clear() { files_.clear(); signature_.clear(); }

        uint32_t fileCount() const { return uint32_t(files_.size()); }
        StringView path(uint32_t i) const { return files_[i].path.view(); }
        StringView text(uint32_t i) const { return files_[i].text.view(); }

        /// 바이트로 씁니다(out 은 비워서 채움, 서명이 있으면 끝에).
        void write(Array<uint8_t>* out) const;

        /// 지금 파일들에 서명합니다(seed 는 비밀 키 씨앗 SEED_SIZE 바이트, 이 함수 안에서 만든 비밀 키는 지움).
        void sign(const uint8_t* seed);
        /// 서명이 key 의 것인지(서명이 없으면 false).
        bool verify(const ScriptKey& key) const;
        bool isSigned() const { return !signature_.empty(); }
        /// 씨앗 → 공개 키.
        static ScriptKey publicKey(const uint8_t* seed);
        /// 바이트를 읽습니다. 틀리면 false 이고 내용은 빈 채(까닭은 error, nullptr 이면 안 적음).
        bool read(const void* data, size_t size, String* error = nullptr);

    private:
        struct File {
            String path;
            String text;
        };
        Array<File> files_;
        Array<uint8_t> signature_;

        /// 서명이 걸리는 앞부분(머리 signatureSize = signatureSize).
        void writeMessage(Array<uint8_t>* out, uint32_t signatureSize) const;
    };
}

#endif // YR_SCRIPT_BUNDLE_H_
