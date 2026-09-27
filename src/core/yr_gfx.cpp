#include "yr_gfx.h"

#include <algorithm>

namespace yr {

    GfxGraph::GfxGraph(){
        createBackend();
    }

    // ExecGraph 의 소멸자는 이 부분이 파괴된 뒤에 돌므로, gfx 연결의 동기화는 여기서 먼저 정리합니다.
    // 실행 순서 연결은 이어서 ExecGraph 의 소멸자가 끊습니다.
    GfxGraph::~GfxGraph(){
        for(auto& [key, e] : gfxPreds){
            unlinkSync(*e.pred, *this, e.sync);
            e.pred->eraseGfxSuccessor(this);
        }
        gfxPreds.clear();

        // 후속이 이 노드를 여러 key 에 걸었을 수 있습니다. 후속마다 그 key 들을 전부 정리하면
        // eraseGfxSuccessor 가 이 목록에서 칸을 하나씩 빼므로, 빌 때까지 반복합니다.
        while(!gfxSuccs.empty()){
            GfxGraph* succ = gfxSuccs.back();
            for(auto it = succ->gfxPreds.begin(); it != succ->gfxPreds.end();){
                if(it->second.pred == this){
                    unlinkSync(*this, *succ, it->second.sync);
                    eraseGfxSuccessor(succ);
                    it = succ->gfxPreds.erase(it);
                }
                else ++it;
            }
        }

        destroyBackend();
    }

    void GfxGraph::eraseGfxSuccessor(GfxGraph* succ){
        auto it = std::find(gfxSuccs.begin(), gfxSuccs.end(), succ);
        if(it != gfxSuccs.end()){
            *it = gfxSuccs.back();
            gfxSuccs.pop_back();
        }
    }

    void GfxGraph::dropGfxKey(int key){
        auto it = gfxPreds.find(key);
        if(it == gfxPreds.end()) return;
        unlinkSync(*it->second.pred, *this, it->second.sync);
        it->second.pred->eraseGfxSuccessor(this);
        gfxPreds.erase(it);
    }

    void GfxGraph::setPredecessor(int key, GfxGraph* pred){
        if(!pred){ setPredecessor(key, nullptr); return; }
        auto it = gfxPreds.find(key);
        if(it != gfxPreds.end() && it->second.pred == pred) return;   // 그대로
        dropGfxKey(key);
        ExecGraph::setPredecessor(key, static_cast<ExecGraph*>(pred));
        gfxPreds.emplace(key, GfxEdge{ pred, linkSync(*pred, *this) });
        pred->gfxSuccs.push_back(this);
    }

    void GfxGraph::setPredecessor(int key, ExecGraph* pred){
        dropGfxKey(key);
        ExecGraph::setPredecessor(key, pred);
    }

    void GfxGraph::setPredecessor(int key, std::nullptr_t){
        dropGfxKey(key);
        ExecGraph::setPredecessor(key, nullptr);
    }
}
