#ifndef YR_ANIM_FORMAT_H_
#define YR_ANIM_FORMAT_H_

// 구운 3D 애니메이션 클립(.yranim)의 파일 꼴(spec-58 AN1). 굽기 도구(tools/yr_gltf)와 런타임 glTF(bakeGltf)가 쓰고, 클립 애셋
// (AnimClipAsset, AN2)이 읽습니다. 엔진의 다른 헤더에 기대지 않습니다.
//
// 모든 값은 리틀 엔디언이고 칸은 4 바이트 단위로 붙어 있습니다. 차례:
//   AnimFileHeader
//   AnimFileChannel × channelCount   채널(대상 노드 하나의 이동·회전·크기 중 하나). 대상·경로 순서는 자유.
//   AnimFileEvent   × eventCount     사건(시각 순, 같은 시각은 넣은 순서 — 타임라인 사건과 같은 규칙).
//   키 시각 timeCount × AnimFileTime  채널마다 [firstTime, firstTime + keyCount), 늘어나는 순서(같은 시각 없음).
//   값 valueCount × float            채널마다 [firstValue, …). 키마다 성분 수(이동·크기 3, 회전 4)만큼, CUBIC 은 키마다
//                                    (들어오는 기울기, 값, 나가는 기울기) 세 벌(glTF CUBICSPLINE 과 같은 차례, 기울기는 값/초).
//   글자 칸 stringBytes(이름, 끝 0 없음) + 4 바이트 맞춤 0 채움
// 파일 크기는 이 합과 같아야 합니다.
//
// 시간은 ns 정수(타임라인 spec-41 과 같은 단위)입니다. 길이 lengthNs 는 0 보다 크고, 키·사건의 시각은 [0, lengthNs] 안입니다.
// 변환은 엔진 규약(왼손, Y 위)입니다. 도구가 굽는 때 바꿉니다(이동 z → −z·배율, 쿼터니언 (x, y, z, w) → (−x, −y, z, w), 기울기도 같음).
// 대상은 노드 이름의 id(타임라인과 같은 32 비트 FNV-1a)로 가리킵니다. 같은 골격(같은 노드 이름)이면 다른 모델에도 씁니다. 굽는 때의
// 모델 노드 번호(targetNode)도 함께 담습니다 — 이름이 비었거나 그 모델 안에서 겹치면 묶는 쪽이 번호로 찾습니다(그때는 그 모델 전용).

#include <cstdint>

namespace yr {

    /// 'YRAN'(리틀 엔디언으로 읽은 값).
    constexpr uint32_t ANIM_FILE_MAGIC = 0x4E415259u;
    /// 형식이 바뀌면 올립니다. 다르면 다시 굽습니다.
    constexpr uint32_t ANIM_FILE_VERSION = 1;
    /// 대상 번호가 없음.
    constexpr uint32_t ANIM_FILE_NONE = 0xFFFFFFFFu;

    /// 채널이 바꾸는 노드 칸. 값이 파일에 그대로 들어가므로 새 값은 맨 뒤에 붙입니다.
    enum class AnimPath : uint32_t {
        /// vec3
        TRANSLATION,
        /// 쿼터니언 (x, y, z, w)
        ROTATION,
        /// vec3
        SCALE,
    };

    /// 키에서 다음 키까지의 보간(채널 하나에 하나 — glTF 와 같음). 회전의 LINEAR 는 nlerp(짧은 길), CUBIC 은 에르미트 뒤 정규화.
    enum class AnimInterp : uint32_t {
        STEP,
        LINEAR,
        CUBIC,
    };

    /// 클립의 기본 반복 꼴(TimelineLoop 와 같은 값). 재생기가 덮어쓸 수 있습니다.
    enum class AnimLoop : uint32_t {
        ONCE,
        REPEAT,
        PINGPONG,
    };

    /// 시각(ns) 하나를 4 바이트 칸 둘로(8 바이트 정렬을 요구하지 않기 위함).
    struct AnimFileTime {
        uint32_t lo, hi;
    };

    struct AnimFileHeader {
        uint32_t magic;
        uint32_t version;
        AnimFileTime length;
        /// AnimLoop
        uint32_t loop;
        uint32_t channelCount;
        uint32_t eventCount;
        uint32_t timeCount;
        uint32_t valueCount;
        uint32_t stringBytes;
        /// 클립 이름(글자 칸).
        uint32_t nameOffset;
        uint32_t nameLength;
    };

    struct AnimFileChannel {
        /// 대상 노드 이름의 id(FNV-1a). 이름이 비었으면 빈 글의 id.
        uint32_t targetId;
        /// 대상 노드 이름(글자 칸).
        uint32_t targetNameOffset;
        uint32_t targetNameLength;
        /// 굽는 때의 모델 노드 번호(ModelFileNode 차례) 또는 ANIM_FILE_NONE.
        uint32_t targetNode;
        /// AnimPath
        uint32_t path;
        /// AnimInterp
        uint32_t interp;
        /// 1 이상.
        uint32_t keyCount;
        uint32_t firstTime;
        uint32_t firstValue;
    };

    struct AnimFileEvent {
        AnimFileTime time;
        /// 사건 id(이름의 FNV-1a — 타임라인 timelineId 와 같은 셈).
        uint32_t id;
        uint32_t nameOffset;
        uint32_t nameLength;
    };

    /// 이름의 id(32 비트 FNV-1a, 바이트 단위 — 타임라인 timelineId 와 같은 셈).
    constexpr uint32_t animNameId(const char* name, uint32_t length) noexcept {
        uint32_t h = 2166136261u;
        for (uint32_t i = 0; i < length; ++i) { h = (h ^ uint8_t(name[i])) * 16777619u; }
        return h;
    }

    static_assert(sizeof(AnimFileTime) == 8, "anim file layout");
    static_assert(sizeof(AnimFileHeader) == 48, "anim file layout");
    static_assert(sizeof(AnimFileChannel) == 36, "anim file layout");
    static_assert(sizeof(AnimFileEvent) == 20, "anim file layout");
}

#endif // YR_ANIM_FORMAT_H_
