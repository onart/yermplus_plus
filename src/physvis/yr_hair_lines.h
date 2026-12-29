#ifndef YR_HAIR_LINES_H_
#define YR_HAIR_LINES_H_

// 헤어의 화면 외곽선(spec-33 H5, STRUCTURE 노드 HAIR_BATCH, HairOutline::SCREEN): 다발 번호와 깊이를 따로 그린 뒤, 장면 패스 안에서 경계를 찾아 선을 긋습니다.
//
//   HairLines lines;
//   lines.create();
//   lines.resize(&hair, width, height, group);          // 장면 타깃과 같은 크기. 크기가 바뀔 때마다
//   scene->setPredecessor(1, lines.node());             // 장면 패스가 읽으므로 그 앞에. 헤어 노드는 안에서 선행으로 겁니다
//   장면의 record 안   hair.draw(pass);  lines.draw(pass, view);
//   덮개가 있으면     hair.draw(BEHIND);  lines.draw(BEHIND);  그림;  hair.draw(FRONT);  lines.draw(FRONT);
//
// 선은 앞에 있는 머리카락의 안쪽에 그려 바깥 윤곽이 굵어지지 않고, 그 머리카락의 깊이로 장면과 깊이 시험을 하므로 얼굴·손 뒤의 선은 저절로 가려집니다.
// 색·굵기·깊이 차는 view 의 outline 칸들(무리 전체에 하나). view 는 그 무리를 그린 보기여야 합니다.
// 화면 회전(android)은 HairBatch 처럼 아직 보지 않습니다. tick 스레드 전용.

#include "../core/yr_array.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"
#include "../core/yr_unique_ptr.h"
#include "yr_hair_batch.h"

#include <cstdint>

namespace yr {

    class HairLines final : PassRecorder {
    public:
        HairLines() = default;
        HairLines(const HairLines&) = delete;
        HairLines& operator=(const HairLines&) = delete;

        /// 셰이더. 실패는 알리고 false.
        bool create();
        /// 번호 타깃을 만듭니다(같은 크기면 그대로, node() 는 그대로인 채 패스만 갈아 끼움). batch 는 이것보다 오래 살아야 합니다. 실패는 알리고 false.
        bool resize(HairBatch* batch, uint32_t width, uint32_t height, uint32_t group = 0);
        /// 번호를 그리는 노드. resize 전이면 nullptr.
        PassGraph* node() const noexcept { return stage.get(); }
        /// 장면 패스의 record 안에서 hair.draw 뒤에.
        void draw(RenderPass& pass, const HairView& view, HairSide side = HairSide::BOTH);

    private:
        void record(RenderPass& pass) override;

        HairBatch* hair = nullptr;
        uint32_t group = 0, width = 0, height = 0;
        ShaderModule vertex, fragment;
        Sampler point;
        UniquePtr<PassGraph> stage;
        ShaderResourceSet set;
        /// 장면 패스의 배치마다.
        struct Made {
            TargetLayout layout;
            Pipeline pipeline;
        };
        Array<Made> pipelines;
    };
}

#endif
