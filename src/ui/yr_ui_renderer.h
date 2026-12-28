#ifndef YR_UI_RENDERER_H_
#define YR_UI_RENDERER_H_

// UI 전용 렌더러(spec-08a P3, Q1). 그리기 목록(yr_ui_draw_list.h)을 윗단 노드의 기록 콜백 안에서 패스에 기록합니다.
// Scene2D·2D 빌트인(SpriteBatch)을 거치지 않고 패스의 원시 함수로 직접 그립니다(규칙 17, 이득은 tests/gpu uiperf).
//
//   ui::Renderer renderer;  renderer.create();
//   struct Recorder : PassRecorder { void record(RenderPass& pass) override { renderer.record(pass, list); } };
//
// 셰이더: src/shaders/ui/(굽기는 src/CMakeLists.txt 의 yr_ui_shaders). 셰이더 한 벌이 모든 종류(색·그림·비트맵 글자·SDF 글자)를 그립니다.
// 그리기: 목록의 줄(같은 텍스처가 이어진 항목)마다 그리기 한 번(setBatching(false) 면 항목마다 한 번). 깊이 시험·쓰기 없음, 보통 알파
//   블렌드(곱하지 않은 알파), 뒷면을 버리지 않음. 패스 전체가 대상이고(뷰포트·가위는 건드리지 않음) 좌표는 패스의 논리 픽셀입니다
//   (클립 규약의 y 방향과 화면 회전은 렌더러가 맞춤).
// 기록 콜백 안에서 하는 일: 목록이 바뀌었으면 목록의 인스턴스 메시에 올리고, 처음 보는 타깃 배치면 파이프라인을, 처음 보는 텍스처면
//   세트를 만듭니다. 그래서 **직렬 노드**(GfxGraph::setParallel 을 켜지 않은 노드)의 기록 콜백에서 부릅니다.
//   텍스처 세트는 렌더러가 쥡니다. 16 개를 넘으면 기록 1024 번 동안 쓰이지 않은 것을 놓습니다(그 텍스처도 놓임).
// 스레드: tick 스레드(직렬 기록 콜백) 전용.

#include <cstdint>
#include "../core/yr_array.h"

#include "../core/yr_gfx_resource.h"

namespace yr {
    class RenderPass;   // core/yr_gfx_pass.h
}

namespace yr::ui {

    class DrawList;

    class Renderer {
    public:
        Renderer();
        ~Renderer();
        Renderer(const Renderer&) = delete;
        Renderer& operator=(const Renderer&) = delete;

        /// 셰이더 모듈·흰 텍스처를 만듭니다. 이미 만들었으면 true. 실패하면 false(DEVICE_LOST 는 조용히, 그 밖에는 디버그에서 알림).
        bool create();
        bool isCreated() const noexcept { return static_cast<bool>(white_); }

        /// 묶음(축 8 (가)): 켜면(기본) 목록의 줄마다 그리기 한 번, 끄면 항목마다 한 번.
        void setBatching(bool on) noexcept { batching_ = on; }
        bool batching() const noexcept { return batching_; }

        /// 목록을 pass 에 기록합니다(위 "기록 콜백 안에서 하는 일"). 만들기 전이면 알리고 아무것도 하지 않습니다.
        void record(RenderPass& pass, const DrawList& list);

        /// 마지막 record 의 그리기 호출 수.
        uint32_t lastDrawCount() const noexcept { return lastDraws_; }

    private:
        struct PipelineSlot {
            TargetLayout layout;
            bool pma;
            Pipeline pipeline;
        };
        struct SetSlot {
            Texture texture;   // 빈 핸들이면 흰색 자리
            ShaderResourceSet set;
            uint64_t lastUse;
        };
        ShaderModule vertex_, fragment_;
        Texture white_;
        Array<PipelineSlot> pipelines_;
        Array<SetSlot> sets_;
        uint64_t records_ = 0;
        uint32_t lastDraws_ = 0;
        bool batching_ = true;
    };
}

#endif // YR_UI_RENDERER_H_
