#ifndef YR_RENDER_PLAN_H_
#define YR_RENDER_PLAN_H_

// 패스 구성(spec-70 RP1): 어떤 패스 종류를 어떤 차례로 어디에 그릴지를 파일 하나(.yrplan, 애셋 종류 RENDER_PLAN, JSON 텍스트를 팩에 그대로)에
// 적고 보기에 겁니다. 코드로 노드를 만들고 View3D::addTarget 을 부르는 길을 대신 불러 주는 층이라, 세울 때만 일하고 그리는 길은 손으로 짠 것과
// 같습니다(프레임마다 하는 일 없음).
//
//   lit.create(LitOutput::TONEMAPPED);  lit.registerNames();          // "lit.opaque" 등이 이 Lit 의 종류를 가리킴
//   draw.pass().registerName("debug.draw");                           // 앱이 만든 종류도 이름을 붙이면 끼울 수 있음
//   assets.addLoader<RenderPlanAsset>();
//   assets.load<RenderPlanAsset>("plans/main", ...);                  // 또는 RenderPlanAsset::builtin("lit.forward", &asset)
//   if (plan.build(asset, &view, &screen, 0, &lit) != RenderPlan::Result::OK) { ... plan.failedName() ... }
//
//   {
//     "plan": 1,                                                      // * 형식의 판
//     "lit": { "output": "TONEMAPPED" },                              // 이 구성이 바라는 Lit 의 꼴(HDR | TONEMAPPED). build 에 준 Lit 과 다르면 거절
//     "targets": {
//       "screen": { "clear": [0.36, 0.56, 0.78, 1], "depth": "AUTO" } // 창(예약 이름). clear 기본 [0, 0, 0, 1], depth AUTO(기본) | NONE
//     },
//     "passes": [                                                     // * 적힌 차례가 곧 그리는 차례
//       { "name": "main",                                             // *
//         "draw": ["lit.depthPrepass", "lit.opaque", "lit.transparent", "debug.draw"],   // * 종류 이름(ScenePass), 이 차례로 그림
//         "write": { "color": ["screen"], "depth": "screen" } }       // * color 는 꼭, depth 를 빼면 깊이 없이 그림
//     ],
//     "unused": ["lit.shadow"]                                        // 일부러 안 그리는 종류 이름(아래 "알림"에서 뺌)
//   }
//
//   * 은 꼭 있어야 하는 칸입니다. 주석(// · /* */)을 쓸 수 있습니다. 모르는 칸은 모두 거절합니다.
//   깊이    AUTO 는 그 백엔드의 화면 깊이입니다: GLES·WebGL 은 D24_UNORM_S8_UINT, 나머지는 D32_FLOAT. Lit 은 깊이가 있어야 합니다.
//   범위    지금은 창에 그리는 패스 하나만 받습니다(SCREEN_ONLY). 중간 타깃·효과 패스는 RP2.
//   이름    draw 의 이름은 build 때 등록되어 있어야 합니다(ScenePass::find). 기술(.yrpipe)이 새로 만드는 종류를 그리려면 기술을 먼저 불러옵니다.
//   크기    창 크기가 바뀌면 화면 노드(PresentGraph)가 깊이까지 다시 만듭니다. 구성을 다시 세우지 않습니다.
//   알림    불러온 기술(DataPipeline)의 pass 줄 가운데 선 구성 어디에서도 그리지 않고 unused 에도 없는 이름이 있으면 경고 로그를 남깁니다(기술 이름과
//           패스 이름). 막지는 않습니다. 구성을 세울 때와, 구성이 선 뒤 기술이 들어올 때 보고 기술·패스마다 한 번입니다. 선 구성이 하나도 없으면
//           (코드로 엮는 앱) 보지 않습니다.
//   수명    RenderPlan 은 보기와 화면 노드보다 먼저 소멸하거나 clear 해야 합니다(감지 안 함). 애셋·Lit 은 build 뒤 놓아도 됩니다.
//   스레드  tick 스레드 전용(parse 는 아무 스레드).

#include <cstddef>
#include <cstdint>
#include <utility>

#include "../core/yr_array.h"
#include "../core/yr_asset_manager.h"
#include "../core/yr_string.h"
#include "yr_scene.h"

namespace yr {
    class LitPipeline;
    enum class LitOutput : uint8_t;   // yr_lit.h

    /// 읽은 구성 파일.
    class RenderPlanAsset {
    public:
        enum class Result : uint32_t {
            OK,
            /// JSON 문법 오류.
            JSON,
            /// plan 이 이 엔진이 아는 판이 아님.
            VERSION,
            /// 모르는 칸(다음 단계의 칸 포함).
            UNKNOWN_FIELD,
            /// 꼭 있어야 하는 칸이 없음.
            MISSING,
            /// 칸의 꼴·값이 맞지 않음(글이 아님, 빈 목록, 모르는 이름, 유한하지 않음 등).
            BAD_VALUE,
            /// 같은 이름이 두 번(draw 안, unused 안, draw 와 unused).
            DUPLICATE,
            /// 창("screen") 밖의 타깃이거나 패스가 둘 이상(RP2).
            SCREEN_ONLY,
        };

        /// 형식의 판("plan").
        static constexpr uint32_t VERSION = 1;

        RenderPlanAsset() = default;
        RenderPlanAsset(RenderPlanAsset&&) noexcept = default;
        RenderPlanAsset& operator=(RenderPlanAsset&&) noexcept = default;
        RenderPlanAsset(const RenderPlanAsset&) = delete;
        RenderPlanAsset& operator=(const RenderPlanAsset&) = delete;

        /// 읽습니다. 실패하면 out 을 비우고, line 에 JSON 문법 오류의 줄(그 밖은 0), where 에 잘못된 칸의 자리("passes[0].draw[2]")를 넣습니다(각각
        /// nullptr 가능).
        static Result parse(const char* text, size_t size, RenderPlanAsset* out, uint32_t* line = nullptr, String* where = nullptr);
        /// Result 의 이름("UNKNOWN_FIELD" 등).
        static const char* resultName(Result r);
        /// 엔진이 가진 구성을 읽습니다. 모르는 이름이면 false(out 은 그대로). 지금은 "lit.forward" 하나: 창에 Lit 기본 셋(깊이 선행·불투명·반투명),
        /// TONEMAPPED, 검정으로 지움, unused 에 lit.shadow.
        static bool builtin(const char* name, RenderPlanAsset* out);

        /// 읽은 것인가.
        bool isLoaded() const noexcept { return !draws_.empty(); }
        const String& passName() const noexcept { return passName_; }
        /// 그릴 종류 이름들(차례대로).
        const Array<String>& draws() const noexcept { return draws_; }
        const Array<String>& unused() const noexcept { return unused_; }
        /// 바라는 Lit 의 꼴이 적혀 있는가("lit" 칸).
        bool hasLit() const noexcept { return hasLit_; }
        LitOutput litOutput() const noexcept { return litOutput_; }
        bool hasDepth() const noexcept { return hasDepth_; }
        const float* clearColor() const noexcept { return clear_; }

    private:
        String passName_;
        Array<String> draws_, unused_;
        LitOutput litOutput_ = LitOutput(0);
        bool hasLit_ = false;
        bool hasDepth_ = false;
        float clear_[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    };

    /// 세부 값은 낮은 8 비트가 RenderPlanAsset::Result, 그 위가 JSON 문법 오류의 줄입니다. 이유와 자리는 로그로 남깁니다.
    template<> struct AssetLoader<RenderPlanAsset> {
        static constexpr AssetType TYPE = AssetType::RENDER_PLAN;
        static constexpr bool HAS_DEPENDENCIES = false;
        using Staged = RenderPlanAsset;
        static bool dependencies(const Array<uint8_t>&, Array<AssetId>*, uint32_t*) { return true; }
        static bool decode(Array<uint8_t>&& bytes, Staged* out, uint32_t* detail);
        template<bool MT> static bool create(Staged&& staged, const detail::AssetDepsOf<MT>&, RenderPlanAsset* out, uint32_t*) {
            *out = std::move(staged);
            return true;
        }
    };

    /// 보기와 화면 노드에 세운 구성.
    class RenderPlan {
    public:
        enum class Result : uint32_t {
            OK,
            /// 애셋이 비었거나(읽지 않음) 보기·화면 노드가 nullptr.
            EMPTY,
            /// "lit" 이 적혀 있는데 Lit 을 주지 않았거나, 만들기 전이거나, 꼴이 다름.
            LIT_MISMATCH,
            /// 그 이름으로 등록된 종류가 없음(failedName).
            UNKNOWN_PASS,
            /// 화면 노드를 이미 다른 것이 그림(기록 콜백이 있음) 또는 그 key 자리에 다른 선행이 있음.
            SCREEN_BUSY,
            /// 보기가 거절(View3D::addTarget, 까닭은 Graphics::lastReason — 지터와 MSAA 등).
            VIEW,
        };

        RenderPlan() = default;
        ~RenderPlan() { clear(); }
        RenderPlan(const RenderPlan&) = delete;
        RenderPlan& operator=(const RenderPlan&) = delete;

        /// 세웁니다: 이름을 종류로 바꾸고, view 가 screen 을 그리게 걸고(addTarget(screen, key, …)), 화면 패스의 지우기 색과 깊이를 정합니다.
        /// 이미 선 것이면 새 것으로 바꿉니다(같은 애셋을 다시 읽었을 때 등). 실패하면 아무것도 바꾸지 않고(섰던 것은 그대로) 까닭을 돌려주며, 로그에도
        /// 남깁니다. lit 은 애셋의 "lit" 과 맞댈 때만 씁니다.
        Result build(const RenderPlanAsset& asset, View3D* view, PresentGraph* screen, int key = 0, const LitPipeline* lit = nullptr);
        /// 풉니다: 보기에서 화면 노드를 빼고 화면 패스를 기본 구성(검정, 깊이 없음)으로 돌립니다. 서지 않았으면 아무것도 하지 않습니다.
        void clear();
        bool isBuilt() const noexcept { return view_ != nullptr; }

        /// Result 의 이름("UNKNOWN_PASS" 등).
        static const char* resultName(Result r);
        /// 마지막 build 가 걸린 종류 이름(UNKNOWN_PASS). 그 밖은 빈 글.
        const String& failedName() const noexcept { return failedName_; }

    private:
        /// 선 구성들이 그리는 종류를 모아 기술의 짝을 보게 합니다(머리말 "알림"). check 가 거짓이면 모으기만.
        static void publish(bool check);

        View3D* view_ = nullptr;
        PresentGraph* screen_ = nullptr;
        int key_ = 0;
        ScenePass kinds_[SCENE_PASS_MAX];
        uint32_t kindCount_ = 0;
        Array<String> unused_;
        String failedName_;
        // 선 구성들의 목록
        RenderPlan* next_ = nullptr;
        static RenderPlan* first_;
    };
}

#endif // YR_RENDER_PLAN_H_
