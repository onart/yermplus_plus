#ifndef YR_ANIM_CLIP_H_
#define YR_ANIM_CLIP_H_

// 3D 애니메이션 클립과 재생기(spec-58 AN2): 노드 TRS 클립 샘플링 → 지역 자세 → 모델 공간 행렬 → 관절 행렬.
//
//   AnimClipAsset   구운 클립(.yranim, yr_anim_format.h). 채널(대상 이름 id·노드 번호·경로·보간)과 키(ns 시각·float 값)를 평평한 배열로
//                   듭니다. 길이·사건은 반복 꼴마다 Timeline 하나(timeline(loop))로 들어 재생기가 TimelinePlayer 를 그대로 씁니다.
//                   그래서 시간·반복·속도·사건 규칙(ns 정수, 16.16 속도, hits() 폴링, 같은 dt 열이면 같은 사건 열)이 타임라인과 같고,
//                   그 Timeline 을 바깥 타임라인의 하위 클립으로 넣을 수 있습니다(AnimPlayer::follow).
//   AnimRig         재생 대상의 노드 계층(ModelAsset 에서: 이름 id·부모·쉼 자세 TRS·골격). 여러 재생기가 나눠 씁니다(살아 있어야 함).
//   AnimPlayer      한 인스턴스의 재생 상태: TimelinePlayer + 채널 → 노드 묶기 + 자세(SoA) + 행렬. tick 스레드 전용, 이동만.
//
// 한 프레임: update(dt) = advance(dt) → sample() → build(). 나눠 부르면 sample 과 build 사이에 열린 관절을 읽고 쓸 수 있습니다.
//   sample   모든 노드를 쉼 자세로 놓고 묶인 채널을 지금 시각에서 샘플링해 덮어씁니다. 회전 LINEAR 는 nlerp(짧은 길), CUBIC 은
//            에르미트 뒤 정규화(spec-58 결정). 첫 키 앞은 첫 값, 마지막 키 뒤는 마지막 값.
//   build    지역 = 이동 · 회전 · 크기, 모델 = 부모 모델 · 지역(부모가 먼저 — ModelAsset 차례). 관절 행렬 = 관절 모델 · 역바인드.
//            행렬은 3x4 행 우선(float 12 개: 행마다 4 — 셰이더 float4x3 의 세 행과 같은 배치, 마지막 행 0 0 0 1 은 담지 않음).
//
// 닫힌 꼴과 열린 꼴(spec-58 축 2): 기본은 닫힌 꼴 — 자세는 안 배열에만 있고 바깥에서 읽거나 쓰지 않습니다. expose(노드, 접근)로 연
// 관절만 작은 따로 목록에 둡니다. READ 는 sample 뒤의 지역 값(read)과 build 뒤의 모델 행렬(modelMatrix, 붙임점), READ_WRITE 는
// 그에 더해 write 로 준 값이 build 에서 그 관절의 샘플 값을 덮어씁니다(release 까지 남음 — 시선 돌리기·IK·붙임점 덮어쓰기). 열지 않은
// 관절에는 비용이 없고, 연 관절이 없으면 닫힌 꼴과 같은 길만 돕니다.
//
// 크로스페이드(spec-58 AN5): crossFade(새 클립, 반복, 길이)는 지금 클립을 "이전 층"으로 옮겨 자기 시각·속도로 계속 흐르게 하고, 새 클립을
// 처음부터 재생합니다. sample 이 두 층을 샘플링해 무게 w = 경과 / 길이로 섞습니다(이동·크기 선형, 회전 nlerp 짧은 길). 섞는 동안 사건(hits)은
// 새 클립 것만입니다. 길이가 지나면(advance) 이전 층을 버립니다. 섞는 도중에 또 부르면 지금 섞인 자세(마지막 sample)를 고정 출발점으로
// 새로 섞습니다(클립이 없을 때도 지금 자세에서). setClip·setRig 는 섞기를 끊습니다. 열린 관절의 read·write 는 섞은 값 위에서입니다.
//
// 묶기: 채널의 대상 이름 id 가 리그 안에서 하나뿐이면 그 노드, 아니면(이름이 비었거나 겹침) 굽는 때의 노드 번호가 리그 안이면 그 번호,
// 둘 다 아니면 그 채널은 건너뜁니다(boundChannels 로 셈).

#include <cstddef>
#include <cstdint>
#include "../core/yr_array.h"
#include "../core/yr_string.h"
#include "../core/yr_anim_format.h"
#include "../core/yr_asset_manager.h"
#include "yr_timeline.h"

namespace yr {

    class ModelAsset;

    /// 채널 하나(파일의 AnimFileChannel 을 풀어 둔 것).
    struct AnimChannel {
        uint32_t targetId = 0;
        uint32_t targetNode = ANIM_FILE_NONE;
        AnimPath path = AnimPath::TRANSLATION;
        AnimInterp interp = AnimInterp::LINEAR;
        uint32_t keyCount = 0;
        /// AnimClipAsset::times() 안 첫 키.
        uint32_t firstTime = 0;
        /// AnimClipAsset::values() 안 첫 값.
        uint32_t firstValue = 0;
    };

    class AnimClipAsset {
    public:
        enum class Result : uint32_t {
            OK,
            /// 머리·표·글자 칸이 파일보다 김.
            TRUNCATED,
            /// .yranim 식별자가 아님.
            BAD_MAGIC,
            /// 모르는 형식 판. 다시 굽습니다.
            BAD_VERSION,
            /// 값이 맞지 않음(길이 0, 모르는 경로·보간·반복, 키 0 개, 키·값 구간이 표 밖, 키 시각이 늘어나지 않거나 길이 밖, 사건 시각 순서·범위,
            /// 글자 칸 밖, 유한하지 않은 값, 파일이 내용보다 김 등).
            CORRUPT,
        };

        AnimClipAsset() = default;
        AnimClipAsset(AnimClipAsset&&) noexcept = default;
        AnimClipAsset& operator=(AnimClipAsset&&) noexcept = default;
        AnimClipAsset(const AnimClipAsset&) = delete;
        AnimClipAsset& operator=(const AnimClipAsset&) = delete;

        /// 바이트를 검사해 풉니다. 아무 스레드에서나 됩니다. 실패하면 out 은 그대로입니다.
        static Result open(const uint8_t* data, size_t size, AnimClipAsset* out);

        const String& name() const noexcept { return name_; }
        uint64_t length() const noexcept { return lengthNs_; }
        /// 파일의 기본 반복 꼴.
        AnimLoop defaultLoop() const noexcept { return loop_; }
        const Array<AnimChannel>& channels() const noexcept { return channels_; }
        /// 채널 c 의 대상 이름(글자 칸 — 묶기 실패를 알릴 때).
        StringView targetName(uint32_t c) const noexcept;
        const Array<uint64_t>& times() const noexcept { return times_; }
        const Array<float>& values() const noexcept { return values_; }
        /// 반복 꼴마다의 정의(길이 = length(), 사건 = 파일의 사건, id 는 이름의 FNV-1a — timelineId 와 같음).
        const Timeline& timeline(AnimLoop loop) const noexcept { return timelines_[uint32_t(loop) < 3 ? uint32_t(loop) : 0]; }

    private:
        String name_;
        String strings_;
        uint64_t lengthNs_ = 0;
        AnimLoop loop_ = AnimLoop::REPEAT;
        Array<AnimChannel> channels_;
        Array<uint32_t> targetNameAt_;   // 채널마다 (글자 칸 위치, 길이) 둘
        Array<uint64_t> times_;
        Array<float> values_;
        Timeline timelines_[3];
    };

    /// 실패의 세부 값은 AnimClipAsset::Result.
    template<> struct AssetLoader<AnimClipAsset> {
        static constexpr AssetType TYPE = AssetType::ANIM_CLIP;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = AnimClipAsset;
        static bool dependencies(const Array<uint8_t>&, Array<AssetId>*, uint32_t*) { return true; }
        static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            const AnimClipAsset::Result r = AnimClipAsset::open(bytes.data(), bytes.size(), out);
            *detail = uint32_t(r);
            return r == AnimClipAsset::Result::OK;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, AnimClipAsset* out, uint32_t*) {
            *out = static_cast<AnimClipAsset&&>(staged);
            return true;
        }
    };

    /// 재생 대상 노드 계층. 노드는 부모가 자식보다 앞입니다.
    class AnimRig {
    public:
        struct Skin {
            /// 관절 노드 번호(정점 JOINTS0 차례).
            Array<uint32_t> joints;
            /// 관절마다 3x4 행 우선(역바인드 4x4 의 위 세 행 — 마지막 행이 0 0 0 1 이 아닌 역바인드는 받지 않음).
            Array<float> inverseBinds;
        };

        /// 모델의 노드·골격으로 짓습니다. 역바인드의 마지막 행이 (0, 0, 0, 1)이 아닌 골격이 있으면 false(out 그대로).
        static bool fromModel(const ModelAsset& model, AnimRig* out);
        /// 손으로: 노드 하나를 붙입니다(부모는 앞 번호 또는 ANIM_FILE_NONE). 번호를 돌려줍니다. 부모가 앞이 아니면 ANIM_FILE_NONE.
        uint32_t addNode(StringView name, uint32_t parent, const float* translation, const float* rotation, const float* scale);

        uint32_t nodeCount() const noexcept { return uint32_t(parents_.size()); }
        uint32_t parent(uint32_t node) const noexcept { return parents_[node]; }
        uint32_t nameId(uint32_t node) const noexcept { return nameIds_[node]; }
        /// 이름 id 가 리그 안에서 하나뿐이면 그 노드, 없거나 겹치면 ANIM_FILE_NONE.
        uint32_t findUnique(uint32_t nameId) const noexcept;
        /// 이름으로(findUnique(animNameId(이름))).
        uint32_t find(StringView name) const noexcept;
        uint32_t skinCount() const noexcept { return uint32_t(skins_.size()); }
        const Skin& skin(uint32_t i) const noexcept { return skins_[i]; }
        /// 쉼 자세 SoA(노드마다 3·4·3).
        const Array<float>& restTranslation() const noexcept { return restT_; }
        const Array<float>& restRotation() const noexcept { return restR_; }
        const Array<float>& restScale() const noexcept { return restS_; }

    private:
        Array<uint32_t> parents_, nameIds_;
        Array<float> restT_, restR_, restS_;
        Array<Skin> skins_;
    };

    /// 열린 관절의 접근.
    enum class AnimAccess : uint8_t {
        READ,
        READ_WRITE,
    };

    /// 지역 자세 하나.
    struct AnimJointValue {
        float translation[3] = { 0, 0, 0 };
        /// 쿼터니언 (x, y, z, w).
        float rotation[4] = { 0, 0, 0, 1 };
        float scale[3] = { 1, 1, 1 };
    };

    class AnimPlayer {
    public:
        static constexpr uint32_t NONE = ANIM_FILE_NONE;
        /// write 의 칸 고르기(AnimPath 비트).
        enum WriteMask : uint8_t {
            WRITE_TRANSLATION = 1u << 0,
            WRITE_ROTATION = 1u << 1,
            WRITE_SCALE = 1u << 2,
            WRITE_ALL = 7u,
        };

        AnimPlayer() = default;
        AnimPlayer(AnimPlayer&&) noexcept = default;
        AnimPlayer& operator=(AnimPlayer&&) noexcept = default;
        AnimPlayer(const AnimPlayer&) = delete;
        AnimPlayer& operator=(const AnimPlayer&) = delete;

        /// 리그를 정합니다(자세·행렬 칸을 노드 수만큼, 쉼 자세로 채우고 build 함). 클립 묶기·열린 관절은 버립니다.
        void setRig(const AnimRig* rig);
        const AnimRig* rig() const noexcept { return rig_; }

        /// 클립을 겁니다(재생기는 처음 자리 — TimelinePlayer::setTimeline 과 같음, play 전에는 시각이 움직이지 않음). nullptr 이면 뗍니다
        /// (자세는 쉼 자세). 리그가 없으면 아무것도 하지 않습니다. 묶인 채널 수는 boundChannels.
        void setClip(const AnimClipAsset* clip, AnimLoop loop);
        void setClip(const AnimClipAsset* clip) { setClip(clip, clip ? clip->defaultLoop() : AnimLoop::REPEAT); }
        /// 크로스페이드(머리말): 지금 속도로 clip 을 처음부터 재생하며 durationNs 동안 지금 클립(또는 섞인 자세)에서 넘어갑니다. 0 이면 setClip 뒤
        /// 바로 재생(섞지 않음). clip 이 nullptr 이면 쉼 자세로 넘어갑니다. 리그가 없으면 아무것도 하지 않습니다.
        void crossFade(const AnimClipAsset* clip, AnimLoop loop, uint64_t durationNs);
        /// 섞는 중.
        bool fading() const noexcept { return fadeLength_ != 0; }
        /// 이전 층의 클립(고정 출발점이면 nullptr).
        const AnimClipAsset* fadingClip() const noexcept { return fadeClip_; }
        /// 이번 sample 의 섞는 무게(새 클립 몫, 섞지 않으면 1).
        float fadeWeight() const noexcept { return fadeLength_ ? float(double(fadeElapsed_) / double(fadeLength_)) : 1.0f; }
        const AnimClipAsset* clip() const noexcept { return clip_; }
        uint32_t boundChannels() const noexcept { return bound_; }
        /// 채널 c 가 묶인 노드(묶이지 않았으면 NONE). c < 지금 클립의 채널 수.
        uint32_t channelNode(uint32_t c) const noexcept { return target_[c]; }

        /// 시각·사건(TimelinePlayer 그대로 — play·seek·pause·resume·setSpeed·hits·finished·time).
        TimelinePlayer& time() noexcept { return player_; }
        const TimelinePlayer& time() const noexcept { return player_; }
        /// 바깥 타임라인을 따라갑니다: sample 이 outer 의 그 인스턴스 시각(instanceTime)을 씁니다(그 인스턴스가 이 클립의 timeline 을 하위로
        /// 든 것이어야 함 — 감지하지 않음). 인스턴스가 안에 있지 않으면 자세를 그대로 둡니다. 사건은 outer 의 hits 에 나옵니다. nullptr 이면 그침.
        void follow(const TimelinePlayer* outer, uint32_t instance) noexcept { outer_ = outer; outerInstance_ = instance; }

        /// 시각을 옮깁니다(follow 중이면 아무것도 — 바깥이 옮김).
        void advance(uint64_t dtNs);
        /// 지금 시각에서 자세를 샘플링합니다.
        void sample();
        /// 자세(열린 쓰기 포함)로 모델·관절 행렬을 짓습니다.
        void build();
        void update(uint64_t dtNs) { advance(dtNs); sample(); build(); }

        // ---- 열린 꼴
        /// 노드를 엽니다. 열린 번호(0 부터)를 돌려줍니다. 이미 열렸으면 같은 번호(접근은 넓은 쪽으로). 노드가 리그 밖이면 NONE.
        uint32_t expose(uint32_t node, AnimAccess access);
        uint32_t exposedCount() const noexcept { return uint32_t(exposed_.size()); }
        uint32_t exposedNode(uint32_t h) const noexcept { return exposed_[h].node; }
        /// sample 뒤의 지역 값(쓰기 앞의 샘플 값).
        const AnimJointValue& read(uint32_t h) const noexcept { return exposed_[h].sampled; }
        /// build 뒤의 모델 공간 3x4(붙임점).
        const float* modelMatrix(uint32_t h) const noexcept { return model_.data() + size_t(exposed_[h].node) * 12; }
        /// READ_WRITE 관절에 값을 씁니다(mask 의 칸만, release 까지 build 마다). READ 관절이면 false.
        bool write(uint32_t h, const AnimJointValue& value, uint8_t mask = WRITE_ALL);
        void release(uint32_t h) noexcept { exposed_[h].mask = 0; }

        // ---- 결과
        /// 노드 n 의 모델 공간 3x4.
        const float* nodeMatrix(uint32_t n) const noexcept { return model_.data() + size_t(n) * 12; }
        /// 골격 s 의 관절 행렬(관절마다 3x4, 관절 차례).
        const float* skinMatrices(uint32_t s) const noexcept { return palette_.data() + size_t(paletteAt_[s]) * 12; }
        /// 지역 자세 SoA(노드마다 3·4·3). 닫힌 꼴의 안 배열 — 시험·윗단 부품용으로 읽기만.
        const Array<float>& poseTranslation() const noexcept { return poseT_; }
        const Array<float>& poseRotation() const noexcept { return poseR_; }
        const Array<float>& poseScale() const noexcept { return poseS_; }

    private:
        struct Exposed {
            uint32_t node = 0;
            AnimAccess access = AnimAccess::READ;
            uint8_t mask = 0;
            AnimJointValue sampled, written;
        };
        const AnimRig* rig_ = nullptr;
        const AnimClipAsset* clip_ = nullptr;
        const TimelinePlayer* outer_ = nullptr;
        uint32_t outerInstance_ = 0;
        uint32_t bound_ = 0;
        TimelinePlayer player_;
        Array<uint32_t> target_;   // 채널마다 노드(NONE = 건너뜀)
        Array<uint32_t> cursor_;   // 채널마다 지난 샘플의 키(앞쪽 찾기의 시작)
        Array<float> poseT_, poseR_, poseS_;
        Array<float> model_;       // 노드마다 12
        Array<float> palette_;     // 관절마다 12
        Array<uint32_t> paletteAt_;
        Array<Exposed> exposed_;
        // 크로스페이드의 이전 층: 살아 있는 클립(fadeClip_ — 시각·묶기·커서) 또는 고정 출발점(fadeClip_ 없음, fade* 자세만)
        const AnimClipAsset* fadeClip_ = nullptr;
        TimelinePlayer fadePlayer_;
        Array<uint32_t> fadeTarget_, fadeCursor_;
        Array<float> fadeT_, fadeR_, fadeS_;
        uint64_t fadeElapsed_ = 0, fadeLength_ = 0;   // 길이 0 = 섞지 않음
    };
}

#endif
