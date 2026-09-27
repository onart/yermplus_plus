#ifndef YR_GFX_H_
#define YR_GFX_H_

#include "yr_exec_graph.h"
#include "../platform/yr_gui.h"

#include <cstddef>
#include <map>
#include <vector>

namespace yr {
    /// 링크된 그래픽스 백엔드의 이름. src/gfx/<backend>/ 의 번역 단위가 정확히 하나 정의합니다.
    const char* backendName() noexcept;

    /// 그래픽스 작업 노드. ExecGraph 의 실행 순서에 더해, **GfxGraph 끼리의 선행 연결마다
    /// 백엔드 동기화 객체**(Vulkan 세마포어 등)를 주고받습니다. 그런 게 필요 없는 백엔드는 빈 구현입니다.
    ///
    /// 선행 설정은 오버로드로 갈립니다.
    /// - GfxGraph* : 실행 순서 + 동기화 연결
    /// - ExecGraph*: 실행 순서만(CPU 작업 등). 같은 key 에 있던 gfx 연결은 먼저 정리합니다
    /// - nullptr   : 해제. gfx 연결이었으면 동기화도 정리합니다
    ///
    /// **GfxGraph 를 ExecGraph* 로 넘기거나, ExecGraph& 를 통해 setPredecessor 를 부르면
    /// 동기화 연결을 건너뜁니다. 금지입니다.** (정적 타입으로 오버로드가 갈리기 때문)
    ///
    /// 백엔드 부분은 불투명한 data 와 private 훅 넷이고, 정의는 링크된 백엔드의 번역 단위가
    /// 합니다. 빌드당 백엔드가 하나라 가상 디스패치를 쓰지 않습니다.
    class GfxGraph : public ExecGraph {
    public:
        GfxGraph();
        ~GfxGraph() override;

        void setPredecessor(int key, GfxGraph* pred);
        void setPredecessor(int key, ExecGraph* pred);
        void setPredecessor(int key, std::nullptr_t);

    protected:
        /// 제출할 때 **기다릴** 동기화 객체들. gfx 선행 연결마다 하나, key 오름차순.
        /// f(void* sync). 연결마다 linkSync 가 준 값 그대로입니다.
        template<class F> void forEachWaitSync(F&& f) const {
            for(auto& kv : gfxPreds) f(kv.second.sync);
        }
        /// 제출할 때 **신호 줄** 동기화 객체들. gfx 후속 연결마다 하나. 순서는 정해져 있지 않습니다.
        template<class F> void forEachSignalSync(F&& f) const {
            for(auto& o : gfxSuccs) f(o.sync);
        }

        void* data{};   // 백엔드 소유

    private:
        struct GfxEdge {
            GfxGraph* pred;
            void* sync;   // linkSync 가 준 것. unlinkSync 에 그대로 돌려줌
        };
        struct GfxOut {
            GfxGraph* succ;
            void* sync;   // 같은 연결의 GfxEdge::sync 와 같은 값
        };

        /// key 에 gfx 연결이 있으면 동기화를 정리하고 목록에서 뺍니다. 실행 순서는 건드리지 않습니다.
        void dropGfxKey(int key);
        /// 이 노드의 gfx 후속 목록에서 (succ, sync) 연결 하나를 뺍니다.
        void eraseGfxSuccessor(GfxGraph* succ, void* sync);

        // ---- 백엔드가 정의 ----------------------------------------------------------
        void createBackend();                                            // 생성자에서. data 준비
        void destroyBackend();                                           // 소멸자에서. data 해제
        static void* linkSync(GfxGraph& pred, GfxGraph& succ);           // 연결 하나의 동기화 객체
        static void unlinkSync(GfxGraph& pred, GfxGraph& succ, void* sync);

        std::map<int, GfxEdge> gfxPreds;   // ExecGraph 의 선행 중 GfxGraph 인 것만, 같은 key
        std::vector<GfxOut> gfxSuccs;      // 연결 하나당 한 칸
    };

    /// 창에 표시하는 싱크 노드. 구 FinalScene 자리입니다.
    ///
    /// 살아 있는 동안 프레임 트리거(PRIORITY_RENDER 의 Updatee)에 싱크로 등록되어, 매 프레임
    /// run(0) 으로 당겨집니다. 0 이므로 중복 검사가 없습니다.
    ///
    /// **지금은 껍데기입니다.** 창 대상 패스 객체가 생기면 execute 가 그 패스로 기록·제출·present
    /// 하고, 백엔드 차이는 패스 객체 안에 있게 됩니다.
    class PresentGraph : public GfxGraph {
    public:
        explicit PresentGraph(Window& window);
        ~PresentGraph() override;

        Window& getWindow() const noexcept { return *window; }

    protected:
        void execute() override;

    private:
        Window* window;
    };
}

#endif
