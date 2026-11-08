#include "yr_gfx_pass.h"
#include "yr_log.h"

namespace yr {

    // PassGraph·ComputeGraph 의 execute 와 RenderPass·ComputePass 의 멤버는 링크된 백엔드의 번역 단위가 정의합니다.

    PassGraph::PassGraph(RenderPass p, PassRecorder* r) : pass(std::move(p)), recorder(r) {}

    PassGraph::~PassGraph() = default;

    void PassGraph::setPass(RenderPass p) {
        YR_GFX_TICK_ONLY();
        pass = std::move(p);
    }

    void PassGraph::copyColorAfter(uint32_t colorIndex, const CopyTarget& target, uint32_t x, uint32_t y) {
        YR_GFX_TICK_ONLY();
        if(colorIndex >= TargetLayout::MAX_COLOR_TARGETS) { YR_DEBUG_ALERT("PassGraph::copyColorAfter color index out of range:", colorIndex); return; }
        if(!target) { YR_DEBUG_ALERT("PassGraph::copyColorAfter with an empty CopyTarget"); return; }
        copyRequests.push_back({ colorIndex, target, x, y });
    }

    void PassGraph::copyDepthAfter(const CopyTarget& target, uint32_t x, uint32_t y) {
        YR_GFX_TICK_ONLY();
        if(!target) { YR_DEBUG_ALERT("PassGraph::copyDepthAfter with an empty CopyTarget"); return; }
        copyRequests.push_back({ detail::PassCopyRequest::DEPTH, target, x, y });
    }

    ComputeGraph::ComputeGraph(ComputeRecorder* r) : recorder(r) {}

    ComputeGraph::~ComputeGraph() = default;

    TransferGraph::TransferGraph(TransferRecorder* r) : recorder(r) {}

    TransferGraph::~TransferGraph() = default;

    // ---- 렌더 패스 사슬 (spec-06f S7a). 사슬 객체·SubpassGraph::execute 는 백엔드, 배치 표는 여기 ----

    SubpassGraph::SubpassGraph(RenderPassChain c, uint32_t s, PassRecorder* r) : chain(std::move(c)), subpass(s), recorder(r) {}

    SubpassGraph::~SubpassGraph() = default;

    void SubpassGraph::setChain(RenderPassChain c) {
        YR_GFX_TICK_ONLY();
        chain = std::move(c);
    }

    namespace detail {
        namespace {
            /// 사슬 배치 표. 번호 = 칸 + 1. 지우지 않으므로(배치 종류는 적음) 가리키는 포인터가 계속 유효합니다.
            std::vector<std::unique_ptr<ChainLayout>>& chainLayouts() {
                static std::vector<std::unique_ptr<ChainLayout>> table;
                return table;
            }
        }

        bool ChainLayout::build(const RenderPassChainCreationOptions& o, ChainLayout* out) {
            if(o.width == 0 || o.height == 0 || o.subpassCount == 0 || o.subpassCount > RenderPassChainCreationOptions::MAX_SUBPASSES) { return false; }
            ChainLayout l;
            uint32_t present = 0;   // 포맷이 있는 색 첨부
            uint32_t loaded = 0;    // 처음부터 내용이 있는 색 첨부(load LOAD)
            for(uint32_t a = 0; a < TargetLayout::MAX_COLOR_TARGETS; ++a) {
                const RenderPassCreationOptions::ColorTarget& c = o.color[a];
                if(static_cast<uint32_t>(c.load) > static_cast<uint32_t>(LoadOp::DONT_CARE) ||
                   static_cast<uint32_t>(c.store) > static_cast<uint32_t>(StoreOp::DISCARD)) { return false; }
                l.color[a] = c.format;
                if(c.format == TextureFormat::NONE) { continue; }
                present |= 1u << a;
                if(c.load == LoadOp::LOAD) { loaded |= 1u << a; }
            }
            if(static_cast<uint32_t>(o.depth.load) > static_cast<uint32_t>(LoadOp::DONT_CARE) ||
               static_cast<uint32_t>(o.depth.store) > static_cast<uint32_t>(StoreOp::DISCARD)) { return false; }
            l.depth = o.depth.format;
            l.subpassCount = o.subpassCount;
            uint32_t written = loaded;
            bool depthWritten = o.depth.load == LoadOp::LOAD;
            for(uint32_t k = 0; k < o.subpassCount; ++k) {
                const RenderPassChainCreationOptions::Subpass& s = o.subpasses[k];
                if(static_cast<uint32_t>(s.depth) > static_cast<uint32_t>(SubpassDepth::INPUT)) { return false; }
                if((s.colorMask & ~present) || (s.inputMask & ~present) || (s.colorMask & s.inputMask)) { return false; }
                if((s.inputMask & ~written) != 0) { return false; }
                if(s.depth != SubpassDepth::NONE && l.depth == TextureFormat::NONE) { return false; }
                if(s.depth == SubpassDepth::INPUT && !depthWritten) { return false; }
                // 깊이 입력만으로는 쓰는 것이 없음(색이 있어야 함)
                if(s.colorMask == 0 && (s.depth == SubpassDepth::NONE || s.depth == SubpassDepth::INPUT)) { return false; }
                written |= s.colorMask;
                depthWritten = depthWritten || s.depth == SubpassDepth::READ_WRITE;
                l.subpasses[k].colorMask = s.colorMask;
                l.subpasses[k].inputMask = s.inputMask | (s.depth == SubpassDepth::INPUT ? CHAIN_INPUT_DEPTH_BIT : 0u);
                l.subpasses[k].depth = s.depth;
            }
            *out = l;
            return true;
        }

        uint32_t ChainLayout::intern(const ChainLayout& layout) {
            YR_GFX_TICK_ONLY(0u);
            std::vector<std::unique_ptr<ChainLayout>>& table = chainLayouts();
            for(size_t i = 0; i < table.size(); ++i) {
                if(*table[i] == layout) { return static_cast<uint32_t>(i + 1); }
            }
            table.push_back(std::make_unique<ChainLayout>(layout));
            return static_cast<uint32_t>(table.size());
        }

        const ChainLayout* ChainLayout::find(uint32_t id) {
            std::vector<std::unique_ptr<ChainLayout>>& table = chainLayouts();
            if(id == 0 || id > table.size()) { return nullptr; }
            return table[id - 1].get();
        }

        TargetLayout ChainLayout::targetLayout(uint32_t id, uint32_t subpass) const {
            TargetLayout t;
            t.color[0] = TextureFormat::NONE;
            if(subpass >= subpassCount) { return t; }
            const Subpass& s = subpasses[subpass];
            for(uint32_t a = 0; a < TargetLayout::MAX_COLOR_TARGETS; ++a) {
                t.color[a] = (s.colorMask >> a) & 1u ? color[a] : TextureFormat::NONE;
            }
            t.depthStencil = s.depth == SubpassDepth::READ_WRITE || s.depth == SubpassDepth::READ_ONLY ? depth : TextureFormat::NONE;
            t.subpass = subpass;
            t.chain = id;
            return t;
        }

        bool ChainLayout::operator==(const ChainLayout& o) const {
            for(uint32_t a = 0; a < TargetLayout::MAX_COLOR_TARGETS; ++a) { if(color[a] != o.color[a]) { return false; } }
            if(depth != o.depth || subpassCount != o.subpassCount) { return false; }
            for(uint32_t k = 0; k < subpassCount; ++k) {
                const Subpass& a = subpasses[k];
                const Subpass& b = o.subpasses[k];
                if(a.colorMask != b.colorMask || a.inputMask != b.inputMask || a.depth != b.depth) { return false; }
            }
            return true;
        }
    }
}
