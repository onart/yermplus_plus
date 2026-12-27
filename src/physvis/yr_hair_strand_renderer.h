#ifndef YR_HAIR_STRAND_RENDERER_H_
#define YR_HAIR_STRAND_RENDERER_H_

// 헤어 가닥 그리기(spec-33 H1, STRUCTURE 노드 HAIR_STRAND_RENDERER): 머리 모양(HairGroom)을 GPU 에서 가닥으로 펴고 띠로 그립니다.
//
//   HairStrandRenderer hair;                       // 컴퓨트 노드. 그리는 패스 노드들의 선행으로 겁니다(Skinning 과 같은 꼴)
//   hair.create();  hair.setGroom(groom);
//   present->setPredecessor(0, &hair);
//   매 프레임   hair.setShape(shape);  hair.setView(view);      // 바뀐 것만 다시 계산
//   record 안   hair.draw(pass);                                // 머리 바탕 + 가닥
//
// 컴퓨트: 기준 가닥을 섞어 가닥 점을 만들고, 다발 한가운데로 모으고, 다발 마디마다 촘촘한 정도를 잽니다. 그리기는 그 버퍼를 바로 읽습니다
// (정점 버퍼·CPU 왕복 없음). 모양·머리가 그대로면 컴퓨트는 아무것도 하지 않습니다.
//
// 합침(정책): 다발 마디에서 가닥 폭의 합이 다발 폭의 mergeLow 배보다 작으면 가닥으로, mergeHigh 배보다 크면 한 덩어리로 그립니다(사이는 이어짐).
// 덩어리에서는 띠가 서로 덮을 만큼 넓어지고 음영·색이 다발 하나의 것이 됩니다. 세계 단위로 재므로 카메라가 움직여도 바뀌지 않습니다.
//
// 앞뒤: 머리카락끼리는 부딪치게 하지 않으므로 겹치는 자리는 깊이를 뿌리 고도로 보정해 순서를 정합니다(사용자 2026-12-27). 내려앉은 가닥은 위에서
// 난 것이 앞(머리 바깥쪽), 위로 날리는 가닥은 위에서 난 것이 뒤. 자리마다 가닥의 방향으로 부호가 이어지며 바뀝니다.
//
// 패스: 깊이 타깃이 있어야 합니다(역 Z). MSAA 면 한 픽셀보다 가는 가닥을 덮은 만큼만 칠합니다(알파 투 커버리지).
// 저장 버퍼·컴퓨트가 없는 백엔드(GLES 3.0·WebGL 2)에서는 supported() 가 false 입니다. android 의 화면 회전은 아직 보지 않습니다(H4).
// tick 스레드 전용.

#include "../core/yr_array.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"
#include "../math/yr_math.h"

#include <cstdint>

namespace yr {
    class HairGroom;

    /// 가닥의 모양과 합침. 길이 단위는 머리 모양과 같습니다.
    struct HairShape {
        /// 다발 한가운데로 모으는 정도 0 ~ 1(끝에서).
        float clump = 0.86f;
        /// 모음이 뿌리에서 얼마나 빨리 시작하는가(작을수록 빨리).
        float clumpPower = 0.7f;
        /// 끝이 벌어지는 정도(0 이면 안 벌어짐).
        float splay = 0.0f;
        /// 다발끼리·가닥끼리의 길이 차 비율.
        float clumpLengthVary = 0.22f;
        float strandLengthVary = 0.05f;
        /// 가닥 반폭.
        float strandWidth = 0.006f;

        /// 합침 세기 0 ~ 1(0 이면 늘 가닥).
        float merge = 1.0f;
        /// 촘촘함(가닥 폭의 합 / 다발 폭)의 문턱.
        float mergeLow = 2.2f;
        float mergeHigh = 4.5f;
        /// 합친 띠의 굵기 배율(1.7 이면 이웃 띠와 넉넉히 겹침).
        float mergeWidth = 1.7f;

        bool operator==(const HairShape& o) const {
            return clump == o.clump && clumpPower == o.clumpPower && splay == o.splay && clumpLengthVary == o.clumpLengthVary &&
                   strandLengthVary == o.strandLengthVary && strandWidth == o.strandWidth && merge == o.merge && mergeLow == o.mergeLow &&
                   mergeHigh == o.mergeHigh && mergeWidth == o.mergeWidth;
        }
    };

    enum class HairViewMode : uint32_t {
        SHADED,
        /// 합침 정도(파랑 = 가닥, 주황 = 덩어리).
        MERGE,
        /// 다발마다 다른 색.
        CLUMPS,
        /// 뿌리 고도(파랑 = 아래, 노랑 = 위).
        ROOT_HEIGHT,
    };

    /// 보기와 머티리얼. 색은 화면(sRGB) 값.
    struct HairView {
        vec3 eye = vec3(0.0f, 0.0f, 5.0f);
        vec3 forward = vec3(0.0f, 0.0f, -1.0f);
        vec3 right = vec3(-1.0f, 0.0f, 0.0f);
        vec3 up = vec3(0.0f, 1.0f, 0.0f);
        float tanX = 0.3f, tanY = 0.3f;
        /// 그림 가운데를 옮길 만큼(NDC x, 오른쪽이 양수).
        float shiftX = 0.0f;
        float nearPlane = 0.05f;
        /// 빛 쪽 방향(단위).
        vec3 light = vec3(0.0f, 1.0f, 0.0f);
        float ambient = 0.28f;

        vec3 hairColor = vec3(0.47f, 0.26f, 0.15f);
        vec3 skinColor = vec3(0.90f, 0.74f, 0.65f);
        /// 다발끼리·가닥끼리의 밝기 차.
        float clumpTone = 0.25f;
        float strandTone = 0.30f;
        float gloss = 0.25f;
        float glossPower = 40.0f;
        /// 덩어리의 둥근 입체감.
        float clumpRound = 1.0f;
        /// 뿌리 고도로 겹친 가닥의 앞뒤를 정하는 깊이 보정의 세기(길이 단위, 0 이면 끔) — 머리말 「앞뒤」.
        float rootOrder = 0.15f;
        HairViewMode mode = HairViewMode::SHADED;
        bool drawHead = true;
        bool drawStrands = true;
    };

    class HairStrandRenderer final : public ComputeGraph, ComputeRecorder {
    public:
        HairStrandRenderer();
        ~HairStrandRenderer() override;
        HairStrandRenderer(const HairStrandRenderer&) = delete;
        HairStrandRenderer& operator=(const HairStrandRenderer&) = delete;

        /// 이 백엔드에서 되는가(COMPUTE·STORAGE_BUFFER).
        static bool supported();

        /// 셰이더·컴퓨트 파이프라인을 만듭니다. 실패는 알리고 false.
        bool create();
        /// 머리 모양을 올립니다(기른 뒤 뿌린 것). 버퍼를 새로 만들고, 실패하면 알리고 false — 앞 머리 모양은 그대로.
        bool setGroom(const HairGroom& groom);
        void setShape(const HairShape& shape);
        void setView(const HairView& view);
        /// 화면 패스·오프스크린 패스의 기록 콜백 안에서 부릅니다. 그리는 패스 노드는 이 노드를 선행으로 두어야 합니다.
        void draw(RenderPass& pass);

        uint32_t strandCount() const noexcept { return strands; }
        uint32_t clumpCount() const noexcept { return clumps; }

        /// 이 그리기가 받는 패스 배치 하나(색·깊이·표본 수)의 파이프라인 둘.
        struct Pipelines {
            TargetLayout layout;
            Pipeline head, strand;
        };

    private:
        void record(ComputePass& pass) override;

        /// 셰이더 hair_view.glsl 의 View 와 같은 배치.
        struct ViewData {
            float v[12][4];
        };

        ShaderModule centerShader, strandShader, clumpShader;
        ComputePipeline centerPipeline, strandPipeline, clumpPipeline;
        ShaderModule strandVertex, strandFragment, headVertex, headFragment;
        Array<Pipelines> pipelines;
        UniformBuffer viewBuffer;
        ShaderResourceSet viewSet;

        ShaderResourceSet sourceSet, resultSet;            // 컴퓨트가 쓰는 세트. 버퍼는 세트가 쥠
        ShaderResourceSet drawSourceSet, drawResultSet;    // 같은 버퍼를 그리기가 읽는 세트
        uint32_t strands = 0, clumps = 0;
        vec3 headRadii;
        float hairline[8] = {};

        HairShape shape;
        bool dirty = false;          // 머리 모양·모양이 바뀌어 컴퓨트를 다시 돌려야 함
        bool computed = false;       // 지금 버퍼에 결과가 있음
        bool drawHead = true, drawStrands = true;
    };
}

#endif
