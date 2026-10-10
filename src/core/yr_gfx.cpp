#include "yr_gfx.h"
#include "yr_update.h"
#include "../platform/yr_gui_internal.h"
#include "yr_update_priority.h"

#include <algorithm>

namespace yr {

    // =====================================================================
    // vsync (창별 설정 - 값은 창 상태 안의 WindowGfx 에)
    // =====================================================================

    void setVSync(const Window& window, bool on){
        if(auto g = detail::windowGfx(window)) g->vsync = on;
    }

    // =====================================================================
    // GfxGraph
    // =====================================================================

    GfxGraph::GfxGraph(){
        createBackend();
    }

    // ExecGraph 의 소멸자는 이 부분이 파괴된 뒤에 돌므로, gfx 연결의 동기화는 여기서 먼저 정리합니다.
    // 실행 순서 연결은 이어서 ExecGraph 의 소멸자가 끊습니다.
    GfxGraph::~GfxGraph(){
        for(auto& [key, e] : gfxPreds){
            unlinkSync(*e.pred, *this, e.sync);
            e.pred->eraseGfxSuccessor(this, e.sync);
        }
        gfxPreds.clear();

        // 후속 연결마다 그 후속의 gfxPreds 에서 해당 key 를 찾아 지웁니다.
        while(!gfxSuccs.empty()){
            const GfxOut o = gfxSuccs.back();
            gfxSuccs.pop_back();
            unlinkSync(*this, *o.succ, o.sync);
            for(auto it = o.succ->gfxPreds.begin(); it != o.succ->gfxPreds.end(); ++it){
                if(it->second.sync == o.sync){ o.succ->gfxPreds.erase(it); break; }
            }
        }

        destroyBackend();
    }

    void GfxGraph::eraseGfxSuccessor(GfxGraph* succ, void* sync){
        for(auto it = gfxSuccs.begin(); it != gfxSuccs.end(); ++it){
            if(it->succ == succ && it->sync == sync){
                *it = gfxSuccs.back();
                gfxSuccs.pop_back();
                return;
            }
        }
    }

    void GfxGraph::dropGfxKey(int key){
        auto it = gfxPreds.find(key);
        if(it == gfxPreds.end()) return;
        unlinkSync(*it->second.pred, *this, it->second.sync);
        it->second.pred->eraseGfxSuccessor(this, it->second.sync);
        gfxPreds.erase(it);
    }

    void GfxGraph::setPredecessor(int key, GfxGraph* pred){
        if(!pred){ setPredecessor(key, nullptr); return; }
        auto it = gfxPreds.find(key);
        if(it != gfxPreds.end() && it->second.pred == pred) return;   // 그대로
        dropGfxKey(key);
        ExecGraph::setPredecessor(key, static_cast<ExecGraph*>(pred));
        void* sync = linkSync(*pred, *this);
        gfxPreds.emplace(key, GfxEdge{ pred, sync });
        pred->gfxSuccs.push_back(GfxOut{ this, sync });
    }

    void GfxGraph::setPredecessor(int key, ExecGraph* pred){
        dropGfxKey(key);
        ExecGraph::setPredecessor(key, pred);
    }

    void GfxGraph::setPredecessor(int key, std::nullptr_t){
        dropGfxKey(key);
        ExecGraph::setPredecessor(key, nullptr);
    }

    // =====================================================================
    // 프레임 트리거
    // =====================================================================

    namespace {
        /// 등록된 싱크를 매 프레임 run(0) 으로 당기는 Updatee.
        /// 첫 싱크가 등록될 때 생기고 마지막 싱크가 빠질 때 사라집니다. 그래서 싱크(창)를
        /// 전부 정리하면 Updator::finalize 전에 알아서 내려갑니다.
        class FrameTrigger final : public Updatee {
        public:
            static void add(ExecGraph* sink){
                if(!inst) inst = new FrameTrigger;
                inst->sinks.push_back(sink);
            }
            static void remove(ExecGraph* sink){
                if(!inst) return;
                auto& v = inst->sinks;
                auto it = std::find(v.begin(), v.end(), sink);
                if(it == v.end()) return;
                if(inst->running){ *it = nullptr; return; }   // 순회 중이면 칸만 비우고 끝에서 정리
                v.erase(it);
                if(v.empty()){ delete inst; inst = nullptr; }
            }

        private:
            FrameTrigger() : Updatee(std::chrono::nanoseconds::zero(), PRIORITY_RENDER) {}

            void update(std::chrono::nanoseconds) override {
                running = true;
                // 등록 순서대로. 도중에 붙은 싱크는 다음 프레임부터(크기를 먼저 잡음).
                const size_t n = sinks.size();
                for(size_t i = 0; i < n; ++i){
                    if(sinks[i]) sinks[i]->run(0);   // 0: 중복 검사 없음
                }
                running = false;
                sinks.erase(std::remove(sinks.begin(), sinks.end(), nullptr), sinks.end());
                if(sinks.empty()){ inst = nullptr; delete this; }   // 자기 update 안의 파괴는 안전(설계 01)
            }

            inline static FrameTrigger* inst = nullptr;
            std::vector<ExecGraph*> sinks;
            bool running = false;
        };
    }

    // =====================================================================
    // PresentGraph
    // =====================================================================

    PresentGraph::PresentGraph(Window& w) : window(&w) {
        FrameTrigger::add(this);
    }

    PresentGraph::~PresentGraph(){
        FrameTrigger::remove(this);
    }

    void PresentGraph::execute(){
        // 껍데기. 창 대상 패스 객체가 생기면 여기서 기록·제출·present 합니다.
        // 제출 시 기다릴 것은 forEachWaitSync, 신호 줄 것은 forEachSignalSync 로 얻습니다.
    }
}
