#include "yr_temporal.h"
#include "../core/yr_gfx.h"
#include "../core/yr_log.h"

namespace yr {
    bool TemporalHistory::advance(const RenderPassCreationOptions& options, bool cut) {
        bool anyColor = false;
        for (uint32_t i = 0; i < TargetLayout::MAX_COLOR_TARGETS; ++i) {
            if (options.color[i].format == TextureFormat::NONE) { continue; }
            anyColor = true;
            if (!options.color[i].sampledAfter) {
                YR_DEBUG_ALERT("TemporalHistory::advance: 색 타깃이 sampledAfter 가 아님(다음 프레임에 읽음)", i);
                return false;
            }
        }
        if (!anyColor) { YR_DEBUG_ALERT("TemporalHistory::advance: 색 타깃이 없음"); return false; }
        // 꼴: 크기·색·깊이 포맷·표본 수(지울 값·load 등은 패스마다 같으니 보지 않음 — 바뀌면 다시 만들지 않고 그대로 씀)
        bool same = made && shape.width == options.width && shape.height == options.height && shape.sampleCount == options.sampleCount
            && shape.depth.format == options.depth.format;
        for (uint32_t i = 0; same && i < TargetLayout::MAX_COLOR_TARGETS; ++i) { same = shape.color[i].format == options.color[i].format; }
        if (!same) {
            RenderPass a = Graphics::createRenderPass(options);
            RenderPass b = a ? Graphics::createRenderPass(options) : RenderPass();
            if (!b) {
                passes[0] = RenderPass();
                passes[1] = RenderPass();
                made = false;
                historyValid = false;
                return false;
            }
            passes[0] = a;
            passes[1] = b;
            shape = options;
            made = true;
            index = 0;
            historyValid = false;
            dropNext = false;
            return true;
        }
        index ^= 1u;
        historyValid = !cut && !dropNext;
        dropNext = false;
        return true;
    }
}
