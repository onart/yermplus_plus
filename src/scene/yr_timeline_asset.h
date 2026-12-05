#ifndef YR_TIMELINE_ASSET_H_
#define YR_TIMELINE_ASSET_H_

// 타임라인 JSON 애셋(spec-41 TL4). 애셋 종류 TIMELINE(JSON 텍스트를 팩에 그대로, 런타임에 읽음). 타임라인만 쓰는 쪽에 애셋 관리자가
// 끌려오지 않게 yr_timeline.h 와 따로 둡니다.
//
//   {
//     "length_ms": 2000,
//     "loop": "once",                                           // once(기본) | repeat | pingpong
//     "events": [ { "name": "hit", "ms": 250 } ],
//     "clips":  [ { "name": "door", "start_ms": 0, "end_ms": 500,
//                   "timeline": "cut/door.timeline" } ],        // 하위 타임라인(선택, 다른 TIMELINE 애셋의 경로)
//     "tracks": [ { "name": "alpha", "components": 1,           // 1~4
//                   "keys": [ { "ms": 0, "value": 0 },          // 1 성분은 수 하나도 됨, 아니면 성분 수만큼의 배열
//                             { "ms": 500, "value": [1], "interp": "hermite",   // step | linear(기본) | hermite — 다음 키까지
//                               "in": [0], "out": [2] } ] } ] // 에르미트 기울기(값/초, 선택 — 없으면 0)
//   }
//
//   이름    id = timelineId(이름)(yr_timeline.h, 32 비트 FNV-1a). 코드 빌더·하위·다른 애셋에서 같은 이름이면 같은 id. 사건·클립·트랙은
//           같은 이름을 함께 써도 됩니다(같은 id). 한 애셋 안에서 다른 이름이 같은 id 가 되면 거절(NAME_COLLISION).
//   시간    ms(유한, 0 이상, 1e9 이하)를 ns 로 반올림. 길이는 0 보다 커야 합니다. 범위·순서(키 시각이 늘어남 등)는 TimelineBuilder 가
//           보고, 거절하면 BUILD(builderResult() 에 빌더의 결과).
//   의존    하위 타임라인(나온 순서, 겹치지 않음). 로더가 하위를 먼저 읽어 Timeline 을 짓고, 하위 참조를 subRefs 로 살려 둡니다.
//           하위는 이미 지은 Timeline 이어야 하므로 순환(자기 자신 포함)은 쓰지 마십시오.
//
//   auto a = assets.load<TimelineAsset>("cut/intro.timeline");
//   player.setTimeline(&a->timeline());
//   const uint32_t alpha = a->timeline().findSlot(timelineId("alpha"));

#include <cstddef>
#include <cstdint>
#include <utility>
#include "../core/yr_array.h"
#include "../core/yr_asset_manager.h"
#include "../core/yr_string.h"
#include "../core/yr_unique_ptr.h"
#include "yr_timeline.h"

namespace yr {

    /// 읽은 타임라인 애셋: 읽은 정의(하위는 경로) + 하위를 묶어 지은 Timeline.
    class TimelineAsset {
    public:
        enum class Result : uint32_t {
            OK,
            /// JSON 문법 오류.
            JSON,
            /// 최상위가 객체가 아니거나 모르는 칸이 있음.
            NOT_OBJECT,
            /// length_ms 가 없거나 유한한 양수가 아님.
            LENGTH,
            /// loop 가 글이 아니거나 모르는 꼴.
            LOOP,
            /// events 가 배열이 아님, 사건이 객체가 아님·name 없음·ms 잘못·모르는 칸.
            BAD_EVENT,
            /// clips 가 배열이 아님, 클립이 객체가 아님·name 없음·start_ms·end_ms 잘못·timeline 이 빈 글·모르는 칸.
            BAD_CLIP,
            /// tracks 가 배열이 아님, 트랙이 객체가 아님·name 없음·components 가 1~4 정수 아님·keys 가 배열 아님·모르는 칸.
            BAD_TRACK,
            /// 키가 객체가 아님·ms 잘못·value·in·out 이 성분 수와 안 맞음·interp 모름·모르는 칸.
            BAD_KEY,
            /// 다른 이름이 같은 id.
            NAME_COLLISION,
            /// 묶을 때: 하위 수가 다르거나 하위가 없음.
            SUB,
            /// 묶을 때: TimelineBuilder 가 거절(builderResult()).
            BUILD,
        };

        TimelineAsset() = default;
        TimelineAsset(TimelineAsset&&) noexcept = default;
        TimelineAsset& operator=(TimelineAsset&&) noexcept = default;
        TimelineAsset(const TimelineAsset&) = delete;
        TimelineAsset& operator=(const TimelineAsset&) = delete;

        /// 읽습니다(아직 Timeline 은 없음 — attachSubs 가 지음). 실패하면 out 을 비우고 line 이 있으면 JSON 문법 오류의 줄(그 밖은 0).
        static Result parse(const char* text, size_t size, TimelineAsset* out, uint32_t* line);
        /// 의존(하위 타임라인들, 나온 순서).
        void dependencies(Array<AssetId>* out) const;
        /// subs[i] 가 subPath(i) 의 타임라인일 때 Timeline 을 짓습니다(관리자 스레드, 로더 create 가 부름). count 는 subCount().
        /// 다시 부르면 다시 짓습니다.
        Result attachSubs(const Timeline* const* subs, uint32_t count);

        uint32_t subCount() const noexcept { return uint32_t(subPaths_.size()); }
        const String& subPath(uint32_t i) const { return subPaths_[i]; }
        /// 지은 정의(attachSubs 가 OK 이기 전에는 빈 것 — 길이 0).
        const Timeline& timeline() const noexcept { return timeline_; }
        /// 마지막 attachSubs 가 BUILD 였을 때 빌더의 결과(그 밖은 OK).
        TimelineBuilder::Result builderResult() const noexcept { return builderResult_; }

        /// 의존 핸들(하위 애셋을 살려 둠, 로더가 채움).
        Array<UniquePtr<detail::ErasedRef>> subRefs;

    private:
        struct Clip { uint64_t startNs, endNs; uint32_t id; uint32_t sub; };   // sub: subPaths_ 번호(없으면 Timeline::NONE)
        struct Track { uint32_t id, components, firstKey, keyCount; };

        uint64_t lengthNs_ = 0;
        TimelineLoop loop_ = TimelineLoop::ONCE;
        Array<TimelineEvent> events_;
        Array<Clip> clips_;
        Array<Track> tracks_;
        Array<TimelineKey> keys_;
        Array<String> subPaths_;
        Timeline timeline_;
        TimelineBuilder::Result builderResult_ = TimelineBuilder::Result::OK;
    };

    template<> struct AssetLoader<TimelineAsset> {
        static constexpr AssetType TYPE = AssetType::TIMELINE;
        static constexpr bool HAS_DEPENDENCIES = true;
        using Staged = TimelineAsset;
        static bool dependencies(const Array<uint8_t>& bytes, Array<AssetId>* out, uint32_t* detail) {
            TimelineAsset a;
            uint32_t line = 0;
            const TimelineAsset::Result r = TimelineAsset::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), &a, &line);
            *detail = uint32_t(r) | (line << 8);
            if (r != TimelineAsset::Result::OK) { return false; }
            a.dependencies(out);
            return true;
        }
        static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            uint32_t line = 0;
            const TimelineAsset::Result r = TimelineAsset::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), out, &line);
            *detail = uint32_t(r) | (line << 8);
            return r == TimelineAsset::Result::OK;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>& deps, TimelineAsset* out, uint32_t* detail) {
            *out = std::move(staged);
            Array<const Timeline*> subs;
            for (size_t i = 0; i < deps.size(); ++i) {
                auto s = deps.template get<TimelineAsset>(i);
                subs.pushBack(s.get() ? &s.get()->timeline() : nullptr);
                if (s.get()) { out->subRefs.pushBack(UniquePtr<detail::ErasedRef>(new detail::RefHolder<TimelineAsset, MT>(std::move(s)))); }
            }
            const TimelineAsset::Result r = out->attachSubs(subs.data(), uint32_t(subs.size()));
            *detail = uint32_t(r) | (uint32_t(out->builderResult()) << 8);
            return r == TimelineAsset::Result::OK;
        }
    };
}

#endif // YR_TIMELINE_ASSET_H_
