#ifndef YR_PIXEL_ART_H_
#define YR_PIXEL_ART_H_

// 픽셀아트로 정리(spec-33 H5, STRUCTURE 노드 PIXEL_ART): 앱이 타깃 하나에 그린 장면을 통째로 큰 픽셀의 그림으로 바꿉니다. 무엇을 그렸는지는 상관없습니다.
//
//   PixelArt art;
//   art.create();
//   art.resize(width, height, 4, recorder);           // 결과의 픽셀 수, 픽셀 하나를 가로세로 몇 표본으로 그릴지. recorder 가 장면을 그림
//   art.source()->setPredecessor(0, &hair);           // 장면을 그리는 노드(width × 4 의 RGBA8 + 깊이). 앞에 돌 것은 앱이 겁니다
//   present->setPredecessor(0, art.node());
//   화면의 record 안   art.draw(pass, x, y, w, h);     // 가장 가까운 픽셀로 키움. 픽셀 크기가 고르려면 w·h 를 결과 크기의 정수 배로
//
// 픽셀마다 표본들을 정한 색으로 맞춘 뒤 가장 많은 색을 고릅니다. 섞지 않으므로 가장자리가 흐려지지 않습니다. 색은 셋 가운데 하나로 정합니다:
//   팔레트(setPalette)   준 색들 가운데 눈에 가장 가까운 것.
//   단계(setLevels)      성분마다 고른 단계.
//   둘 다 없으면         비슷한 표본끼리 묶어 가장 많은 묶음의 평균.
// 표본의 알파가 0.5 밑이면 빈 표본이고, 빈 표본이 가장 많은 픽셀은 결과도 투명합니다 — 바탕을 투명하게 지우면 2D 그림으로 쓸 수 있습니다.
// 장면은 화면(sRGB) 값으로 그려야 합니다(RGBA8_UNORM). tick 스레드 전용.
//
// 깜빡임: 두 색의 표본 수가 비슷한 픽셀은 조금만 움직여도 왔다 갔다 합니다. setStability 를 주고 프레임마다 advance 를 부르면, 지난 결과의 색이
// 지금 표본에도 있을 때 그 색에 표를 더 줍니다. 지금 표본에 없는 색은 남지 않으므로 잔상은 없지만, 클수록 가장자리가 조금 늦게 따라옵니다.

#include "../core/yr_array.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"
#include "../core/yr_unique_ptr.h"
#include "../math/yr_math.h"

#include <cstdint>

namespace yr {

    class PixelArt final : public PassRecorder {
    public:
        static constexpr uint32_t MAX_PALETTE = 64, MAX_SAMPLES = 4;

        PixelArt() = default;
        PixelArt(const PixelArt&) = delete;
        PixelArt& operator=(const PixelArt&) = delete;

        /// 셰이더·파이프라인. 실패는 알리고 false.
        bool create();
        /// 타깃들을 만듭니다(같으면 그대로, 노드는 그대로인 채 패스만 갈아 끼움). samples 는 1 ~ MAX_SAMPLES. 실패는 알리고 false.
        /// clear = 장면을 지울 색(sRGB)과 알파.
        bool resize(uint32_t width, uint32_t height, uint32_t samples, PassRecorder* scene, const vec4& clear = vec4(0.0f, 0.0f, 0.0f, 0.0f));
        /// 장면을 그리는 노드와 결과를 내는 노드(장면 노드를 선행으로 둠). resize 전이면 nullptr.
        PassGraph* source() const noexcept { return sourceStage.get(); }
        PassGraph* node() const noexcept { return stage.get(); }
        /// 결과(RGBA8_UNORM, width × height). 안정(setStability)을 쓰면 advance 마다 둘을 번갈아 씁니다.
        const Texture& output() const noexcept { return results[index]; }

        /// 지난 결과의 색에 더 줄 표(픽셀의 표본 수에 대한 몫 0 ~ 1). 0 이면 지난 결과를 보지 않음(기본).
        void setStability(float share) noexcept { stability = share; }
        /// 새 프레임. tick 에서 그래프가 돌기 전에 한 번. 지난 advance 뒤로 노드가 돌지 않았으면 그대로 둡니다. cut 이면(장면이 바뀜) 지난 결과를 버림.
        void advance(bool cut = false);

        /// 정한 색들(sRGB 0 ~ 1). count 0 이면 없앰. 너무 많으면 알리고 그대로.
        void setPalette(const vec3* colors, uint32_t count);
        /// 팔레트가 없을 때 성분마다의 단계 수(2 ~ 256, 0 이면 없음).
        void setLevels(uint32_t levels);

        /// 화면 패스 등의 record 안에서, 타깃 픽셀 자리(왼쪽 위가 원점)에. 투명한 픽셀은 그리지 않음.
        void draw(RenderPass& pass, float x, float y, float width, float height);

        void record(RenderPass& pass) override;

    private:
        uint32_t width = 0, height = 0, samples = 0;
        uint32_t paletteCount = 0, levels = 0;
        float stability = 0.0f;
        uint32_t index = 0;             // 이번에 쓰는 결과. 다른 하나가 지난 결과
        bool drawn = false, previousValid = false;
        vec4 palette[MAX_PALETTE];
        ShaderModule vertex, fragment, drawVertex, drawFragment;
        Pipeline pipeline;
        Sampler point;
        UniformBuffer colors;
        RenderPass passes[2];
        Texture results[2];
        ShaderResourceSet sets[2], drawSets[2];
        UniquePtr<PassGraph> sourceStage, stage;   // stage 가 먼저 사라짐
        struct Made {
            TargetLayout layout;
            Pipeline pipeline;
        };
        Array<Made> pipelines;
    };
}

#endif
