#ifndef YR_GFX_NODE_DATA_H_
#define YR_GFX_NODE_DATA_H_

namespace yr::detail {

    /// GfxGraph::data 가 가리키는 노드별 백엔드 상태의 공통 기반(백엔드의 PresentData·PassData). destroyBackend 가 이 타입으로 지웁니다.
    ///
    /// 살아 있는 노드는 침입형 양방향 목록에 걸려 있어, 디바이스를 놓을 때 백엔드가 노드가 쥔 것(스왑체인·명령 풀·세마포어 등 — 핸들
    /// 자원 목록 LiveList 에 없는 것)을 놓습니다(spec-62). 목록은 디바이스 컨텍스트와 따로라 컨텍스트가 없을 때 만든 노드도 걸립니다.
    /// 만들기·지우기·순회 모두 tick 스레드 전용입니다.
    class GfxNodeData {
    public:
        GfxNodeData() {
            next = head;
            if(head) head->prev = this;
            head = this;
        }
        virtual ~GfxNodeData() {
            if(cursor == this) cursor = next;   // 순회 중에 다음 차례가 지워짐
            if(prev) prev->next = next;
            else head = next;
            if(next) next->prev = prev;
        }
        GfxNodeData(const GfxNodeData&) = delete;
        GfxNodeData& operator=(const GfxNodeData&) = delete;

        /// 디바이스에 딸린 것을 모두 놓습니다. 디바이스가 쉬고 있고(또는 잃었고) 내지 않은 기록은 버린 뒤여야 합니다. 노드는 살아 있고,
        /// 새 디바이스에서 다시 돌면 다시 만듭니다.
        virtual void releaseDeviceObjects() = 0;

        /// 살아 있는 노드 모두에 releaseDeviceObjects. 도는 중에 노드(자기 자신 포함)가 지워져도 됩니다.
        static void releaseAll() {
            cursor = head;
            while(cursor) {
                GfxNodeData* n = cursor;
                cursor = n->next;
                n->releaseDeviceObjects();
            }
        }
    private:
        GfxNodeData* prev = nullptr;
        GfxNodeData* next = nullptr;
        inline static GfxNodeData* head = nullptr;
        inline static GfxNodeData* cursor = nullptr;   // releaseAll 의 다음 차례
    };
}

#endif
