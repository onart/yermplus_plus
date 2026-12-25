#include "yr_exec_graph.h"
#include "yr_log.h"

#include "yr_algorithm.h"

namespace yr {

    namespace {
        // 현재 run 재귀 깊이. 0 이 아니면 어떤 execute 안에 있는 것입니다.
        uint32_t depth = 0;

        inline void checkNotRunning([[maybe_unused]] const char* what){
#ifndef NDEBUG
            if(depth) LOGWITH("ExecGraph: structure changed during run:", what);
#endif
        }
    }

#if YR_GPU_CAPTURE
    const detail::ExecGraphWatch* detail::execGraphWatch = nullptr;
#endif

    ExecGraph::~ExecGraph(){
        checkNotRunning("destructor");
#if YR_GPU_CAPTURE
        if(detail::execGraphWatch) detail::execGraphWatch->destroyed(this);
#endif
        for(auto& [key, pred] : preds){
            pred->unlinkSuccessor(this);
        }
        // 후속은 이 노드를 여러 키에 걸었을 수 있습니다. 전부 지웁니다.
        // 같은 후속이 succs 에 여러 칸 있을 수 있으나 두 번째부터는 지울 것이 없습니다.
        for(ExecGraph* succ : succs){
            for(auto it = succ->preds.begin(); it != succ->preds.end();){
                if(it->second == this) it = succ->preds.erase(it);
                else ++it;
            }
        }
    }

    void ExecGraph::unlinkSuccessor(ExecGraph* succ){
        auto it = yr::find(succs.begin(), succs.end(), succ);
        if(it != succs.end()){
            *it = succs.back();
            succs.popBack();
        }
    }

    void ExecGraph::setPredecessor(int key, ExecGraph* pred){
        checkNotRunning("setPredecessor");
        auto it = preds.locate(key);
        if(it != preds.end()){
            if(it->second == pred) return;
            it->second->unlinkSuccessor(this);
            if(pred) it->second = pred;
            else preds.erase(it);
        }
        else{
            if(!pred) return;
            preds.tryEmplace(key, pred);
        }
        if(pred) pred->succs.pushBack(this);
    }

    ExecGraph* ExecGraph::getPredecessor(int key) const{
        auto it = preds.locate(key);
        return it != preds.end() ? it->second : nullptr;
    }

    bool ExecGraph::hasSuccessor(const ExecGraph* node) const noexcept{
        return yr::find(succs.begin(), succs.end(), node) != succs.end();
    }

    void ExecGraph::run(uint64_t frame){
        // 순환(특히 frame 0 은 스탬프가 끊어 주지 않음)과 과도한 깊이를 여기서 끊습니다.
        if(depth >= MAX_DEPTH){
            LOGWITH("ExecGraph: depth limit", MAX_DEPTH, "reached. cycle?");
            return;
        }
        if(frozen) return;   // 자기와 이 경로의 선행을 거름. 스탬프도 남기지 않음
        if(frame != 0){
            if(stamp == frame) return;
            stamp = frame;
        }
#if YR_GPU_CAPTURE
        const detail::ExecGraphWatch* watch = detail::execGraphWatch;
        if(watch) watch->begin(this, frame, depth == 0);
#endif
        ++depth;
        for(auto& [key, pred] : preds){
            pred->run(frame);
        }
        if(!locked) execute();   // 잠금은 자기 일만 거름
        --depth;
#if YR_GPU_CAPTURE
        if(watch) watch->end(this, depth == 0);
#endif
    }
}
