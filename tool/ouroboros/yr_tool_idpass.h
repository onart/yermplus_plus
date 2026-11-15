#ifndef YR_TOOL_IDPASS_H_
#define YR_TOOL_IDPASS_H_

// 툴 ID 패스(spec-17 T3 P2·P6): 장의 그릴 것을 화면 밖 타깃에 값 하나로 다시 그립니다. 씬(S)을 고치지 않고, 툴이 매 프레임 그릴 것
// (메시·mvp·값)을 모아(draws) 공개 gfx 로 그립니다. 두 벌을 씁니다.
//   고르기  타깃 R32_UINT(값 = 노드 칸 번호 + 1, 0 = 없음 — G10c 정수 포맷, 지우기 clearUint 0, 블렌드 없음), copySource.
//           누른 프레임에만 노드를 걸어 돌리고 그 픽셀 1×1 을 복사합니다(copyPixel). 읽기는 툴이 다음 tick 에(1~2 프레임 늦음).
//   윤곽    타깃 R8_UNORM(값 1 = 고른 것) + 깊이, 둘 다 sampledAfter. 선택이 있는 동안만 매 프레임(ViewOverlay 가 가장자리를 읽음).
// 정점은 위치만 읽습니다(F32×3, 간격·자리는 그릴 것마다 — 파이프라인은 (간격, 자리, 모양)마다 하나를 prepare 가 만듦). 깊이는 역 Z,
// GTE(같은 깊이면 뒤에 그린 것 — 펼친 아이가 부모 모델을 이김), 컬링 없음. 스키닝·인스턴스는 정적 자세(첫 인스턴스)입니다.

#include <cstdint>
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_array.h"

#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_gfx_pass.h"
#include "../../src/math/yr_math.h"

namespace yr::tool {

    class IdPass final : public PassRecorder {
    public:
        struct Draw {
            Mesh mesh;
            /// 0 이면 메시 전체(DrawItem 과 같음).
            uint32_t first = 0, count = 0;
            uint32_t stride = 48, positionOffset = 0;
            Topology topology = Topology::TRIANGLE_LIST;
            /// 패스의 클립 규약으로 만든 투영 × 뷰 × 모델.
            cmat4 mvp;
            /// 고르기에 쓸 값(칸 번호 + 1). 윤곽은 늘 1 을 씀(값은 보지 않음).
            uint32_t value = 1;
        };

        /// format 은 R32_UINT(고르기 — tool_id.frag) 또는 R8_UNORM(윤곽 — tool_mask.frag). 셰이더를 만듭니다.
        bool create(TextureFormat format);
        /// 크기를 바꿉니다(새 패스 노드 — 옛 노드는 old 로, 앞 프레임이 쓸 수 있어 툴이 몇 tick 뒤에 놓음). 실패면 nullptr.
        PassGraph* resize(uint32_t width, uint32_t height, UniquePtr<PassGraph>* old);
        PassGraph* node() const noexcept { return node_.get(); }
        /// 이번에 그릴 것(툴이 비우고 채움).
        Array<Draw>& draws() noexcept { return draws_; }
        /// 그릴 것의 파이프라인을 만듭니다(tick — record 는 찾기만). 못 만든 것은 그리지 않습니다.
        void prepare();
        /// 다음 실행 끝에 픽셀 (x, y) 를 1×1 복사 받는 쪽(pixelTarget)으로 복사합니다(고르기 판, copySource). 범위 밖이면 false.
        bool copyPixel(uint32_t x, uint32_t y);
        const CopyTarget& pixelTarget() const noexcept { return pixel_; }

        void record(RenderPass& pass) override;

    private:
        struct Cached {
            uint32_t stride, offset;
            Topology topology;
            Pipeline pipeline;   // 비었으면 실패
        };
        TextureFormat format_ = TextureFormat::NONE;
        ShaderModule vertex_, fragment_;
        TargetLayout layout_;
        UniquePtr<PassGraph> node_;
        CopyTarget pixel_;
        Array<Cached> pipelines_;
        Array<Draw> draws_;
        uint32_t width_ = 0, height_ = 0;
    };
}

#endif // YR_TOOL_IDPASS_H_
