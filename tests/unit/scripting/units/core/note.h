#ifndef YU_NOTE_H_
#define YU_NOTE_H_

// unit/scripting 단위 꼴 시험(spec-37 JIb): 굽기 단위 core 의 C++ 공개 헤더. 생성기가 clang 으로 읽어 스텁(yu::Note·yu::Tween)을 만들고,
// 스크립트는 yu::Tween 을 @transient 로, yu::Note 를 애셋 칸 yr::AssetRef<yu::Note> 로 씁니다(시험 애셋 — gfx 없이 BLOB 글자).

#include <utility>
#include "core/yr_asset_manager.h"
#include "core/yr_string.h"

namespace yu {
    struct Note {
        yr::String text;
    };
    struct Tween {
        float t = 0.5f;
    };
    /// 스텁의 메서드 가리기(class 기본 private, AccessSpecDecl 로 바뀜).
    class Gauge {
    public:
        float level() const { return v; }
    private:
        float secret() const { return v * 2; }
        float v = 1;
    };
}

namespace yr {
    template<> struct AssetLoader<yu::Note> {
        static constexpr AssetType TYPE = AssetType::BLOB;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = String;
        static bool dependencies(const Array<uint8_t>&, Array<AssetId>*, uint32_t*) { return true; }
        static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t*) {
            out->assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
            return true;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, yu::Note* out, uint32_t*) {
            out->text = std::move(staged);
            return true;
        }
    };
}

#endif // YU_NOTE_H_
