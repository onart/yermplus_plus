#ifndef YR_EXEC_GRAPH_H_
#define YR_EXEC_GRAPH_H_

#include <cstdint>
#include "yr_array.h"
#include "yr_map.h"
#include "yr_gpu_capture_abi.h"   // 빌드 스위치 YR_GPU_CAPTURE

namespace yr {

#if YR_GPU_CAPTURE
    class ExecGraph;
    namespace detail {
        /// 프레임 캡처(spec-65 FC)가 노드 실행을 보는 자리. sink 는 바깥에서 부른 run(재귀의 뿌리).
        struct ExecGraphWatch {
            void (*begin)(const ExecGraph* graph, uint64_t frame, bool sink);
            void (*end)(const ExecGraph* graph, bool sink);
            void (*destroyed)(const ExecGraph* graph);
        };
        /// 캡처 모듈이 올라 있는 동안만 nullptr 이 아님(yr_gpu_capture.cpp).
        extern const ExecGraphWatch* execGraphWatch;
    }
#endif

    /// 실행 그래프의 노드. 당기기(pull) 모델입니다.
    ///
    /// 노드는 자기 **선행**만 등록합니다. 싱크에서 run 하면 선행을 키 오름차순으로 먼저
    /// run 하고, 그다음 자기 execute 를 부릅니다. 싱크에서 닿지 않는 노드는 돌지 않습니다.
    ///
    /// **프레임 번호가 0 이 아니면 한 노드는 그 프레임에 한 번만 실행됩니다.** 여러 싱크가 같은
    /// 선행을 공유해도 그렇습니다. **0 이면 중복 검사를 하지 않고** 부를 때마다 선행까지 전부
    /// 다시 돕니다(공유 선행도 경로마다). 같은 일을 여러 번 해야 할 때는 0 으로 돌리거나,
    /// 노드를 그 수만큼 만듭니다 - 그래서 노드는 가볍게 유지합니다.
    ///
    /// 동기화 객체는 여기 없습니다. 공통 계층의 그래프는 **실행 순서**이고, 세마포어 같은 것은
    /// 백엔드가 숨깁니다(설계 03).
    ///
    /// 수명: 선행·후속 연결을 양쪽에 들고, 어느 쪽이 먼저 파괴되어도 소멸자가 양쪽을 끊습니다.
    /// 복사·이동 불가 - 다른 노드들이 주소를 들고 있습니다.
    ///
    /// 스레드: tick 스레드 전용. run 도중(= 어떤 execute 안)에 구조를 바꾸는 것
    /// (setPredecessor, 노드 파괴)은 금지입니다. 디버그 빌드에서 로그로 잡습니다.
    class ExecGraph {
    public:
        /// run 재귀 깊이 상한. 싱크를 1 로 세어 이 길이의 사슬까지 실행되고, 더 깊은 노드는
        /// 실행하지 않고 로그를 남깁니다. 순환 검사를 따로 하지 않으므로 이것이 순환의 안전장치입니다
        /// (frame 0 은 스탬프가 재귀를 끊어 주지 않습니다).
        static constexpr uint32_t MAX_DEPTH = 32;

        ExecGraph() = default;
        virtual ~ExecGraph();

        ExecGraph(const ExecGraph&) = delete;
        ExecGraph& operator=(const ExecGraph&) = delete;

        /// key 자리에 선행을 둡니다. 같은 key 에 있던 것은 대체되고, pred 가 nullptr 이면 해제입니다.
        /// 키가 작을수록 먼저 run 됩니다. 키 하나에 선행 하나입니다(멀티맵 아님).
        /// 같은 선행을 여러 키에 둘 수는 있지만 frame != 0 이면 한 프레임에 한 번만 돕니다.
        /// 순환은 검사하지 않습니다 - run 의 MAX_DEPTH 가 끊습니다.
        void setPredecessor(int key, ExecGraph* pred);

        /// key 자리의 선행. 없으면 nullptr.
        ExecGraph* getPredecessor(int key) const;

        /// node 가 이 노드를 선행으로 건 후속인지. 이 노드의 후속 목록에서 포인터만 비교하고 node 를 읽지 않으므로, 이미 파괴된
        /// 노드의 주소를 넘겨도 됩니다(파괴된 후속은 소멸자가 목록에서 뺐으므로 거짓). 선행이 후속의 생사를 알 때 씁니다.
        bool hasSuccessor(const ExecGraph* node) const noexcept;

        /// 선행을 먼저, 그다음 자기를 실행합니다. 보통은 프레임 트리거가 싱크에 대해 부릅니다.
        /// frame != 0: 이미 이 frame 에 실행됐으면 아무것도 하지 않습니다.
        /// frame == 0: 중복 검사 없이 매번 실행합니다. 스탬프도 남기지 않습니다.
        /// 얼린 노드는 자기와 (이 경로의) 선행을 거르고, 잠근 노드는 자기 execute 만 거릅니다.
        void run(uint64_t frame);

        /// 얼리면 run 이 이 노드에서 바로 돌아갑니다. **이 노드와, 이 노드를 거쳐 닿는 선행이
        /// 걸러집니다.** 같은 선행이 얼지 않은 다른 경로로도 닿으면 그쪽에서는 돕니다.
        /// 스탬프를 남기지 않으므로, 같은 프레임에 풀고 다시 run 하면 돕니다.
        void freeze(bool on) noexcept { frozen = on; }

        /// 잠그면 선행은 평소대로 돌리고 **이 노드의 execute 만** 거릅니다. 스탬프는 평소대로 남깁니다.
        void lock(bool on) noexcept { locked = on; }

    protected:
        /// 노드의 일. 선행이 전부 끝난 뒤 불립니다. 기본은 아무것도 하지 않습니다 -
        /// 선행을 묶기만 하는 합류 노드로 쓸 수 있습니다.
        virtual void execute() {}

    private:
        void unlinkSuccessor(ExecGraph* succ);   // 이 노드의 후속 목록에서 succ 하나를 뺌

        Map<int, ExecGraph*> preds;
        Array<ExecGraph*> succs;   // 연결 하나당 한 칸. 같은 후속이 여러 키로 걸면 여러 칸
        uint64_t stamp = 0;   // 마지막으로 실행한 0 이 아닌 frame. 0 은 기록하지 않으므로 겹치지 않음
        bool frozen = false;
        bool locked = false;
    };
}

#endif // YR_EXEC_GRAPH_H_
