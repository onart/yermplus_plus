#ifndef YR_STAGE_RECORD_H_
#define YR_STAGE_RECORD_H_

// 초기화의 장(spec-12 J1) - 내부 기록. 장 파일(.yrstage)을 해석한 결과이고, 세계에 놓기(yr_stage.h 의 Stage)와 나뉩니다(축 6).
// 기록은 레지스트리 없이 만들어지는 불변 애셋입니다. 칸 값은 "수 목록 / 불 / 문자열 / 참조" 로만 들고, 형식 맞추기·모르는 칸·
// 옛 이름 옮기기는 놓을 때 레지스트리가 합니다. 같은 장 파일은 여러 번 품어도 애셋 관리자 캐시에서 하나입니다.
//
// 파일은 JSON(주석 허용)입니다. 판 번호는 머리의 "stage" 입니다.
//
//     // 주석
//     {
//       "stage": 1,
//       "nodes": [
//         { "key": "lamp",
//           "parts": [ { "type": "Spin", "speed": 1.5, "axis": [0, 1, 0] },
//                      { "type": "Follow", "target": "@player" } ],
//           "children": [ { "key": "bulb" } ] },
//         { "key": "door1",
//           "embed": "prefabs/door.yrstage",
//           "override": [ { "node": "hinge", "type": "Spin", "speed": 3 } ] }
//       ]
//     }
//
//   노드      key(선택, 장 안 유일, '/'·'@' 없음)·id·parts·children·embed·override 만 둡니다. 다른 이름은 해석 오류입니다.
//             id 는 툴이 매기는 변하지 않는 노드 번호(선택, 소문자 16진 글자 16 자까지, 0 아님 — JSON 수는 64 비트가 정확하지 않아 글자)
//             입니다. 열쇠 find 와 별개이고 놓기는 쓰지 않습니다(Stage 는 write 로 다시 쓰려고만 듦). 판 번호는 그대로 1 입니다.
//             nodes 와 children 의 순서가 노드 순(준비 훅 순서)이고, 기록은 전위 순으로 펼쳐 부모 번호를 듭니다.
//   부품      "type" 이 부품 이름이고 나머지 이름이 칸입니다. 순서가 노드 안 부품 순입니다.
//   칸 값     수 → 수 1개, 수 배열(1~4) → 수 목록, true/false → 불, "@열쇠" → 노드 참조("@" 는 빈 참조),
//             "@@…" → '@' 로 시작하는 글자, 그 밖의 글자 → 글자. null·객체·5개 이상 배열은 해석 오류입니다.
//             참조 열쇠는 그 칸을 적은 장 안에서 풉니다. 품은 노드는 "품은노드/안쪽" 경로로 가리킵니다.
//   품기      embed 는 장 파일 경로(애셋 STAGE)이고, 그 장의 노드들이 이 노드의 자식으로 생깁니다.
//             override 는 안쪽 노드 열쇠(경로)·부품 이름·칸 = 값입니다. embed 없는 override 는 해석 오류입니다.
//
// 해석 실패의 세부 값(애셋 DECODE): 낮은 8 비트가 Result, 그 위가 줄 번호(1 부터, JSON 문법 오류만 앎. 모르면 0)입니다.

#include <cstdint>
#include "yr_unique_ptr.h"
#include "yr_array.h"
#include "yr_string.h"

#include "../math/yr_math.h"
#include "yr_asset_manager.h"
#include "yr_generic_update.h"

namespace yr {

    /// 장 파일의 판. 머리의 "stage" 값이 이보다 크면(새 판) 해석 오류입니다.
    constexpr uint32_t STAGE_FILE_VERSION = 1;

    /// 장 안 노드 열쇠. 64 비트 FNV-1a 이고 컴파일 타임에 셀 수 있습니다. 0 은 열쇠 없음입니다.
    ///   StageKey("lamp")          글자
    ///   StageKey(17)              정수 - 십진 글자 "17" 의 해시라 파일의 "key": "17" 과 같습니다
    ///   StageKey("door1/hinge")   품은 노드 - 전체 경로의 해시
    struct StageKey {
        uint64_t hash = 0;

        constexpr StageKey() = default;
        constexpr StageKey(StringView s) {
            if (s.empty()) { return; }
            uint64_t h = 14695981039346656037ull;
            for (char c : s) {
                h ^= uint8_t(c);
                h *= 1099511628211ull;
            }
            hash = h;
        }
        constexpr StageKey(const char* s) : StageKey(StringView(s)) {}
        constexpr explicit StageKey(int64_t n) {
            char digits[24] = {};
            size_t count = 0;
            const bool negative = n < 0;
            uint64_t u = negative ? uint64_t(0) - uint64_t(n) : uint64_t(n);
            do {
                digits[count++] = char('0' + u % 10);
                u /= 10;
            } while (u != 0);
            if (negative) { digits[count++] = '-'; }
            uint64_t h = 14695981039346656037ull;
            while (count > 0) {
                h ^= uint8_t(digits[--count]);
                h *= 1099511628211ull;
            }
            hash = h;
        }
        constexpr explicit StageKey(int n) : StageKey(int64_t(n)) {}

        constexpr explicit operator bool() const { return hash != 0; }
        constexpr bool operator==(const StageKey& k) const { return hash == k.hash; }
        constexpr bool operator!=(const StageKey& k) const { return hash != k.hash; }
    };

    /// 칸 값(레지스트리 없이 든 꼴).
    struct StageValue {
        enum class Kind : uint8_t {
            /// 값 없음.
            NONE,
            /// 수 목록(count 1~4). 정수·실수를 가리지 않고 double 로 듭니다(int32·uint32 는 정확).
            NUMBERS,
            /// 불.
            BOOL,
            /// 글자(문자열·enum 이름).
            STRING,
            /// 노드 참조. text 가 열쇠(경로)이고 비면 빈 참조입니다.
            REF,
            /// 코드 빌더가 넣은 런타임 엔티티(파일에는 없음).
            ENTITY,
            /// 배열 칸의 값(spec-53 J2D-2). count 는 원소 하나의 수 개수(1·2·3·4, 빈 목록은 0)이고 list 는 원소 차례로 펼친 수입니다.
            /// 파일 꼴: [] = 빈 목록, 수 다섯 이상의 평평한 배열 = count 1, 길이가 같은(1~4) 수 배열들의 배열 = count 그 길이.
            /// 수 1~4 개의 평평한 배열은 NUMBERS 로 읽으니 FLOAT_ARRAY 칸은 그것도 받습니다.
            LIST,
        };
        Kind kind = Kind::NONE;
        uint8_t count = 0;
        bool flag = false;
        double numbers[4] = {};
        DeepCopyArray<double> list;
        DeepCopyString text;
        Entity entity{ nullptr };
    };

    struct StageFieldRecord {
        DeepCopyString name;
        StageValue value;
    };

    struct StagePartRecord {
        DeepCopyString type;
        DeepCopyArray<StageFieldRecord> fields;
    };

    /// 품은 장의 칸 덮어쓰기. node 는 품은 장 안의 열쇠(더 깊이 품었으면 "a/b" 경로)입니다.
    struct StageOverrideRecord {
        DeepCopyString node;
        DeepCopyString type;
        DeepCopyArray<StageFieldRecord> fields;
    };

    struct StageNodeRecord {
        /// 빈 것 = 열쇠 없음(find 로 못 찾고 덮어쓰기 대상이 못 됨).
        DeepCopyString key;
        /// 변하지 않는 노드 번호("id"). 0 = 없음.
        uint64_t id = 0;
        /// 같은 기록 안 부모 노드 번호(자기보다 앞). -1 = 뿌리.
        int32_t parent = -1;
        DeepCopyArray<StagePartRecord> parts;
        /// 품은 장 경로. 빈 것 = 품지 않음.
        DeepCopyString embed;
        DeepCopyArray<StageOverrideRecord> overrides;
    };

    /// 장 파일의 해석 결과. 노드는 전위 순(부모가 자식보다 앞)입니다.
    class StageRecord {
    public:
        enum class Result : uint32_t {
            OK,
            /// JSON 문법 오류(줄 번호를 앎).
            SYNTAX,
            /// 맨 위가 객체가 아니거나 nodes 가 배열이 아님.
            NOT_OBJECT,
            /// "stage" 판 번호가 없거나 정수가 아님.
            NO_VERSION,
            /// 판 번호가 0 이거나 STAGE_FILE_VERSION 보다 큼.
            BAD_VERSION,
            /// 노드가 객체가 아니거나 parts·children·override 가 배열이 아님.
            BAD_NODE,
            /// 열쇠가 글자가 아니거나 '/'·'@' 를 품음.
            BAD_KEY,
            /// 같은 열쇠가 둘(해시 충돌 포함).
            DUPLICATE_KEY,
            /// 부품이 객체가 아니거나 type 이 빈 글자가 아님.
            BAD_PART,
            /// 칸 값이 null·객체, 수와 배열이 섞인 배열, 안쪽 배열의 길이가 0·5 이상이거나 서로 다름, 안쪽에 수 아닌 원소.
            BAD_VALUE,
            /// override 항목이 객체가 아니거나 node·type 이 없음, 또는 embed 없는 override.
            BAD_OVERRIDE,
            /// 맨 위·노드에 모르는 이름.
            UNKNOWN_MEMBER,
            /// embed 가 빈 글자가 아닌 글자가 아님.
            BAD_EMBED,
            /// id 가 소문자 16진 글자 1~16 자가 아니거나 0.
            BAD_ID,
        };

        StageRecord() = default;
        StageRecord(const StageRecord& r);
        StageRecord& operator=(const StageRecord& r);
        StageRecord(StageRecord&&) noexcept = default;
        StageRecord& operator=(StageRecord&&) noexcept = default;
        ~StageRecord();

        /// 텍스트(JSON, 주석 허용)를 해석합니다. 실패하면 out 은 비고, line 에 문법 오류 줄(모르면 0)을 씁니다.
        static Result parse(const char* text, size_t size, StageRecord* out, uint32_t* line = nullptr);
        /// Result 의 이름("BAD_VALUE" 등 — 툴의 실패 까닭 글).
        static const char* resultName(Result r);
        /// 기록을 텍스트로 씁니다(들여쓰기 2). 칸 이름·판은 읽은 그대로입니다. ENTITY 값은 쓸 수 없어 빈 참조 "@" 로 씁니다.
        String write() const;

        /// 품은 장들의 식별자(경로가 같으면 하나).
        void dependencies(Array<AssetId>* out) const;
        /// 애셋 관리자의 create 자리에서 의존 핸들을 붙잡고 노드마다 품은 기록을 잇습니다. 하나라도 없으면 false.
        template<bool MT> bool bind(const detail::AssetDepsOf<MT>& deps);
        /// 코드 빌더용: 노드 하나에 품은 기록을 직접 잇습니다(핸들을 붙잡음).
        void bindEmbed(size_t node, const AssetRef<StageRecord>& record);
        void bindEmbed(size_t node, const AssetRefMT<StageRecord>& record);
        /// 타입 지운 핸들로 잇습니다(장이 놓은 노드를 다시 놓을 때 — embeddedHold 로 받은 것). hold 는 복제해 붙잡습니다.
        void bindEmbed(size_t node, const StageRecord* record, const detail::ErasedRef& hold);
        /// 노드가 품은 기록의 핸들 사본(타입 지운 꼴). 품지 않았거나 잇지 않았으면 빈 것.
        UniquePtr<detail::ErasedRef> embeddedHold(size_t node) const;

        /// 노드가 품은 기록. 품지 않았거나 아직 잇지 않았으면 nullptr.
        const StageRecord* embedded(size_t node) const { return node < embeds.size() ? embeds[node] : nullptr; }

        uint32_t version = STAGE_FILE_VERSION;
        Array<StageNodeRecord> nodes;

    private:
        /// 노드마다 품은 기록(nodes 와 길이가 같거나 빔).
        Array<const StageRecord*> embeds;
        /// 품은 기록의 핸들(타입 지운 꼴, MT 판 둘 다)과 각 핸들을 이은 노드 번호(holders 와 길이가 같음).
        Array<UniquePtr<detail::ErasedRef>> holders;
        Array<uint32_t> holderNodes;
    };

    /// 코드 빌더: 같은 내부 기록을 만들거나(빈 것에서) 덧붙입니다(파일 기록에서). 절차적 배치용입니다.
    ///
    ///     StageBuilder b;
    ///     const int32_t lamp = b.addNode("lamp");
    ///     b.addPart(lamp, "Spin").set("speed", 1.5f).set("axis", vec3(0, 1, 0));
    ///     b.addPart(lamp, "Follow").setRef("target", "player");
    ///     StageRecord r = b.build();
    class StageBuilder {
    public:
        StageBuilder() = default;
        /// 기록 사본에서 시작합니다(덧붙이기).
        explicit StageBuilder(const StageRecord& base) : record(base) {}

        /// 노드를 더하고 번호를 돌려줍니다. parent 는 앞서 더한 노드 번호(-1 = 뿌리).
        int32_t addNode(StringView key, int32_t parent = -1);
        /// 노드에 부품을 더합니다. 뒤따르는 set 이 이 부품에 들어갑니다.
        StageBuilder& addPart(int32_t node, StringView type);
        /// 노드에 장을 품습니다. path 는 쓰기용 경로입니다.
        StageBuilder& embed(int32_t node, StringView path, const AssetRef<StageRecord>& inner);
        /// 품은 장의 칸 덮어쓰기를 더합니다. 뒤따르는 set 이 이것에 들어갑니다.
        StageBuilder& addOverride(int32_t node, StringView innerNode, StringView type);

        StageBuilder& set(StringView field, bool v);
        StageBuilder& set(StringView field, int32_t v);
        StageBuilder& set(StringView field, uint32_t v);
        StageBuilder& set(StringView field, float v);
        StageBuilder& set(StringView field, const vec2& v);
        StageBuilder& set(StringView field, const vec3& v);
        StageBuilder& set(StringView field, const vec4& v);
        StageBuilder& set(StringView field, const quat& v);
        /// 배열 칸(FLOAT_ARRAY·VEC2_ARRAY·VEC3_ARRAY·VEC4_ARRAY)의 값. count 0 이면 빈 목록입니다.
        StageBuilder& set(StringView field, const float* v, size_t count);
        StageBuilder& set(StringView field, const vec2* v, size_t count);
        StageBuilder& set(StringView field, const vec3* v, size_t count);
        StageBuilder& set(StringView field, const vec4* v, size_t count);
        /// 글자(string 칸·enum 이름). const char* 를 따로 받는 것은 bool 로 바뀌지 않게 하려는 것입니다.
        StageBuilder& set(StringView field, const char* v);
        StageBuilder& set(StringView field, StringView v);
        /// 노드 참조 칸에 런타임 엔티티(장 밖 엔티티 등)를 넣습니다.
        StageBuilder& set(StringView field, const Entity& v);
        /// 노드 참조 칸에 열쇠를 적습니다(시트와 같은 꼴, 빈 것 = 빈 참조).
        StageBuilder& setRef(StringView field, StringView key);

        /// 만든 기록을 내줍니다. 빌더는 빈 것이 됩니다.
        StageRecord build();

    private:
        StageRecord record;
        /// 다음 set 이 들어갈 칸 목록. addPart·addOverride 전이면 nullptr.
        Array<StageFieldRecord>* target = nullptr;
    };

    template<> struct AssetLoader<StageRecord> {
        static constexpr AssetType TYPE = AssetType::STAGE;
        static constexpr bool HAS_DEPENDENCIES = true;
        using Staged = StageRecord;
        static bool dependencies(const Array<uint8_t>& bytes, Array<AssetId>* out, uint32_t* detail) {
            StageRecord r;
            uint32_t line = 0;
            const StageRecord::Result result = StageRecord::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), &r, &line);
            *detail = uint32_t(result) | (line << 8);
            if (result != StageRecord::Result::OK) { return false; }
            r.dependencies(out);
            return true;
        }
        static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
            uint32_t line = 0;
            const StageRecord::Result result = StageRecord::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), out, &line);
            *detail = uint32_t(result) | (line << 8);
            return result == StageRecord::Result::OK;
        }
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>& deps, StageRecord* out, uint32_t* detail) {
            *out = std::move(staged);
            *detail = 0;
            return out->bind(deps);
        }
    };

    template<bool MT> bool StageRecord::bind(const detail::AssetDepsOf<MT>& deps) {
        embeds.assign(nodes.size(), nullptr);
        holders.clear();
        holderNodes.clear();
        for (size_t n = 0; n < nodes.size(); ++n) {
            if (nodes[n].embed.empty()) { continue; }
            // 의존 식별자는 경로가 같으면 하나이고 관리자가 소문자로 접으므로, 같은 꼴로 접어 찾습니다.
            String folded = nodes[n].embed.clone();
            for (char& c : folded) { if (c >= 'A' && c <= 'Z') { c = char(c - 'A' + 'a'); } }
            for (size_t i = 0; i < deps.size(); ++i) {
                String id = deps.id(i).path.clone();
                for (char& c : id) { if (c >= 'A' && c <= 'Z') { c = char(c - 'A' + 'a'); } }
                if (deps.id(i).type != AssetType::STAGE || id != folded) { continue; }
                auto r = deps.template get<StageRecord>(i);
                if (!r.get()) { return false; }
                embeds[n] = r.get();
                holders.emplaceBack(new detail::RefHolder<StageRecord, MT>(std::move(r)));
                holderNodes.pushBack(uint32_t(n));
                break;
            }
            if (!embeds[n]) { return false; }
        }
        return true;
    }
}

#endif // YR_STAGE_RECORD_H_
