#ifndef YR_GFX_PASS_H_
#define YR_GFX_PASS_H_

// 명령 기록: 패스(타깃 + 기록 원시 함수), 패스 노드(실행·동기화 단위), 기록 콜백(PassRecorder), 그리기 하나의 기술(DrawItem),
//       컴퓨트 패스·노드(ComputePass·ComputeGraph·ComputeRecorder, 준고급 GfxFeature::COMPUTE).
// 정의는 링크된 백엔드의 번역 단위가 합니다(빌드당 백엔드 하나). 백엔드와 무관한 부분은 yr_gfx_pass.cpp 입니다.
//
// 흐름: 노드(PassGraph, 화면이면 PresentGraph)가 execute 에서 패스를 열고 PassRecorder::record(pass) 를 부릅니다.
//       PassRecorder 는 패스의 원시 함수나 record(DrawItem) 로 그리기를 하나씩 기록하고, 노드가 패스를 닫아 제출합니다.
//       노드는 그릴 것을 보유하지 않습니다(목록·컬링·정렬은 윗단 몫).
// 스레드: 전부 tick 스레드에서. 원시 함수는 노드가 record 를 부르는 동안에만 유효합니다(밖에서 부르면 알림 후 무시).
//       병렬 기록 노드(GfxGraph::setParallel)는 record 를 작업 스레드에서 부를 수 있습니다. 그 안에서 되는 일은 yr_gfx_resource.h 머리의
//       스레드 절과 같습니다. 한 기록 콜백 객체를 병렬 노드 여럿이 가리키면 동시에 불릴 수 있고, 그 안전은 콜백 쪽 책임입니다.
//       같은 패스를 든 병렬 노드 둘은 같은 타깃을 쓰는 것이라 알리고 둘째를 직렬로 돌립니다.
// 좌표: 뷰포트·가위는 타깃 왼쪽 위가 원점인 픽셀 사각형입니다(창·입력 좌표와 같음). 깊이는 역 Z 라 지울 값 기본 0.
// 동기화: 같은 그래픽스 큐 안의 노드 사이는 배리어입니다(세마포어 아님). 노드의 선행 연결(GfxGraph::setPredecessor)이
//       "앞 노드가 쓴 것을 이 노드가 읽음"의 순서를 정합니다.

#include "yr_gfx.h"

namespace yr {

    class RenderPass;

    namespace detail {
        /// PassGraph::copyColorAfter·copyDepthAfter 의 요청 하나. 백엔드의 PassGraph::execute 가 소비합니다.
        struct PassCopyRequest {
            static constexpr uint32_t DEPTH = UINT32_MAX;
            /// 색 타깃 번호. DEPTH 면 깊이 타깃.
            uint32_t colorIndex;
            CopyTarget target;
            uint32_t x;
            uint32_t y;
        };
    }

    // =====================================================================
    // 그리기 하나
    // =====================================================================

    /// 그리기 하나의 기술. RenderPass::record 가 이것을 원시 함수 호출로 풀어 기록합니다.
    /// 리소스 칸은 날포인터입니다. 기록하는 동안만 읽고, 리소스는 지연 해제라 GPU 가 쓰는 중에 사라지지 않습니다.
    /// 소유 참조는 이 요소를 만든 쪽(윗단에 등록된 항목)이 쥡니다.
    struct DrawItem {
        /// 필수입니다. nullptr 이면 그리지 않고 YR_DEBUG_ALERT 로 알립니다(빠뜨린 실수인지 확인). 같은 파이프라인이 이어지면 다시 묶지 않습니다.
        const Pipeline* pipeline = nullptr;
        /// 세트 자리 0~3. nullptr 이면 직전 바인딩을 유지합니다. 파이프라인이 선언하지 않은 번호는 묶지 않고 건너뜁니다.
        const ShaderResourceSet* sets[SHADER_SET_COUNT] = {};
        /// 위에서 묶는 세트들에 든 동적 UBO·동적 저장 버퍼의 칸 번호(바이트가 아니라 칸). 세트 번호 순, 세트 안에서는 바인딩 순으로 이어 붙입니다.
        const uint32_t* dynamicIndices = nullptr;
        uint32_t dynamicIndexCount = 0;
        /// 정점 + 인덱스. nullptr 이면 널 메시입니다(정점 버퍼 없이 count 개의 정점을 그림 — 셰이더가 gl_VertexIndex 로 만듦).
        const Mesh* mesh = nullptr;
        /// 인스턴스 데이터(인덱스 없는 메시). 없으면 nullptr.
        const Mesh* instances = nullptr;
        /// 정점(인덱스가 있으면 인덱스) 범위. count 가 0 이면 메시 전체입니다.
        /// 널 메시에 count 0 은 그릴 것이 없으므로 그리지 않고 YR_DEBUG_ALERT 로 알립니다(실수인지 확인).
        uint32_t first = 0;
        uint32_t count = 0;
        /// first·firstInstance 가 0 이 아닐 때 셰이더가 읽는 정점·인스턴스 번호(gl_VertexIndex·gl_InstanceIndex)에 시작 값이 더해지는지는
        /// 백엔드마다 다릅니다(Vulkan 은 더하고, D3D 의 SV_VertexID·SV_InstanceID 와 GL 계열의 gl_InstanceID 는 더하지 않음). 엔진은 보정하지
        /// 않으니 번호를 읽는 셰이더는 시작 값을 직접 넘깁니다(push 등). 속성으로 읽는 인스턴스 데이터는 어느 백엔드든 firstInstance 부터입니다.
        uint32_t firstInstance = 0;
        uint32_t instanceCount = 1;
        /// push 상수 바이트(오프셋 0 부터 pushSize 바이트). 가리키는 메모리는 record 호출 동안만 유효하면 됩니다. 없으면 nullptr·0.
        const void* push = nullptr;
        uint32_t pushSize = 0;
        /// 직접 기록 훅. 있으면 위 칸은 보지 않고(pipeline 이 nullptr 이어도 됨) hook(pass, hookUser) 만 부릅니다(패스의 원시 함수를 직접 씀).
        /// 그리지 않고 세트만 정하는 요소(예: 공급 처음의 세트 0)도 훅으로 씁니다. 훅이 없는 요소는 늘 그리기 하나입니다.
        void (*hook)(RenderPass& pass, void* user) = nullptr;
        void* hookUser = nullptr;
    };

    // =====================================================================
    // 패스
    // =====================================================================

    /// 타깃을 열 때 기존 내용을 어떻게 할지.
    enum class LoadOp : uint32_t {
        /// 지울 값으로 지웁니다.
        CLEAR,
        /// 이전 내용을 이어받습니다.
        LOAD,
        /// 상관없음(전부 덮어쓸 때).
        DONT_CARE,
    };

    /// 타깃을 닫을 때 내용을 어떻게 할지.
    enum class StoreOp : uint32_t {
        STORE,
        /// 버립니다(이 패스 안에서만 쓰는 깊이 등).
        DISCARD,
    };

    struct RenderPassCreationOptions {
        /// 타깃 크기. 화면 패스(PresentGraph::setPassOptions)에서는 무시하고 스왑체인 크기를 씁니다.
        uint32_t width = 0;
        uint32_t height = 0;

        struct ColorTarget {
            /// NONE 이면 이 칸 없음. 앞에서부터 빈칸 없이 채웁니다. 화면 패스의 color[0] 은 스왑체인이라 포맷을 무시합니다.
            TextureFormat format = TextureFormat::NONE;
            LoadOp load = LoadOp::CLEAR;
            float clear[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            StoreOp store = StoreOp::STORE;
            /// 끝나면 셰이더가 읽음: 패스가 끝날 때 셰이더 읽기 레이아웃으로 넘겨 두므로, 받는 노드는 colorTarget(i) 를 세트에 넣어 읽기만 하면 됩니다.
            /// 만들 때부터 그 레이아웃이라(내용은 정해지지 않음) 패스 노드가 아직 돌지 않았어도 읽을 수 있습니다.
            /// 같은 패스 안에서 자기 타깃을 읽는 세트는 그리기 때 알리고 건너뜁니다.
            bool sampledAfter = false;
            /// 복사·읽기(G5)의 원본으로 씀. 타깃 이미지의 용도는 이 두 표시로 정해집니다.
            bool copySource = false;
        } color[TargetLayout::MAX_COLOR_TARGETS];

        struct DepthTarget {
            /// NONE 이면 깊이 타깃 없음.
            TextureFormat format = TextureFormat::NONE;
            LoadOp load = LoadOp::CLEAR;
            /// 역 Z 라 기본 0(먼 쪽).
            float clearDepth = 0.0f;
            uint32_t clearStencil = 0;
            StoreOp store = StoreOp::DISCARD;
            bool sampledAfter = false;
            bool copySource = false;
        } depth;
    };

    /// 렌더 타깃 묶음과 기록 원시 함수. 크기를 바꾸는 길은 없고, 새로 만듭니다(그 타깃을 읽던 세트도 새로 만듦).
    /// 원시 함수는 이 패스를 든 노드가 PassRecorder::record 를 부르는 동안에만 유효합니다.
    class RenderPass : public detail::GfxHandle<RenderPass> {
        YR_GFX_HANDLE_BODY(RenderPass)
    public:
        uint32_t width() const;
        uint32_t height() const;
        /// 이 패스에서 쓸 수 있는 파이프라인의 타깃 배치(색 포맷·깊이 포맷·표본 수). 다른 배치의 파이프라인은 알림 후 건너뜁니다.
        TargetLayout targetLayout() const;
        /// 화면 패스에서 클립 공간에 곱해야 할 시계 방향 회전(90° 단위, 0~3). android 프리로테이션이고, 오프스크린 패스는 늘 0.
        /// width()·height() 는 회전 전(논리) 크기입니다.
        uint32_t rotationQuarters() const;
        /// 이 패스에 그릴 투영·역투영에 넘길 클립 규약(yr_projection.h). 화면 패스는 NATIVE_CLIP_CONVENTION 이고, 오프스크린 패스는
        /// GLES·WebGL 만 Z_MINUS1_Y_FLIPPED 입니다(렌더 타깃 행 순서를 다른 백엔드와 맞춤 — 감김은 백엔드가 맞추므로 그대로 둠).
        ClipConvention clipConvention() const;
        /// sampledAfter 로 만든 색 타깃 i·깊이 타깃을 텍스처로 꺼냅니다(세트에 넣어 읽음). 아니면 빈 핸들.
        Texture colorTarget(uint32_t i) const;
        Texture depthTarget() const;

        // ---- 원시 함수(기록 중에만) ----
        /// 기본은 타깃 전체. 깊이 범위는 0~1 고정입니다. 사각형은 width()·height() 의 논리(회전 전) 좌표이고, 화면 패스가 프리로테이션
        /// 중이면 백엔드가 이미지 좌표로 돌려 넣습니다(그리는 쪽은 클립 공간 회전만 곱함). 가위의 화면 밖 부분은 잘라 냅니다.
        void setViewport(float x, float y, float width, float height);
        void setScissor(int32_t x, int32_t y, uint32_t width, uint32_t height);
        /// 같은 파이프라인이면 생략합니다. 파이프라인 레이아웃이 바뀌어 앞서 묶은 세트가 풀리면 다음 그리기 전에 다시 묶습니다.
        void bindPipeline(const Pipeline& pipeline);
        /// 세트 자리 slot 에 쓸 세트를 정합니다. 실제로는 다음 그리기 직전에, 그때 파이프라인이 선언한 자리만 묶으므로
        /// 파이프라인보다 먼저 불러도 되고(예: 공급 처음에 세트 0), 선언하지 않은 자리는 건너뛰되 정한 것은 남습니다.
        /// 같은 세트·같은 칸 번호가 이미 묶여 있으면 생략합니다. 갱신 가능 UBO 는 그리기 때의 사본을 씁니다.
        /// dynamicIndices 는 세트에 든 동적 UBO·동적 저장 버퍼마다 칸 번호 하나(동적 UBO 먼저, 각각 세트를 만들 때의 순서).
        /// 개수가 다르거나 칸을 넘으면 알리고 무시.
        void bindSet(uint32_t slot, const ShaderResourceSet& set, const uint32_t* dynamicIndices = nullptr, uint32_t dynamicIndexCount = 0);
        /// push 상수 [offset, offset + size). 파이프라인을 묶은 뒤에 부르고, 오프셋·크기는 4 의 배수입니다.
        /// 지금 파이프라인의 push 크기를 넘으면 알림 후 무시. push 크기가 다른 파이프라인으로 바꾸면 값이 남지 않으니 다시 부릅니다.
        void push(const void* data, uint32_t size, uint32_t offset = 0);
        /// 그리기. mesh 가 nullptr 이면 널 메시(count 개 정점). count 0 은 메시 전체(first 부터). 같은 메시면 다시 묶지 않습니다.
        /// 인스턴스 메시가 있으면 instanceCount 0 은 그 전체입니다. 메시 간격·흐름이 파이프라인과 다르거나 범위를 넘으면 알리고 건너뜁니다.
        /// 파이프라인을 묶기 전이거나 널 메시에 count 0 이면 그리지 않고 YR_DEBUG_ALERT 로 알립니다.
        /// 파이프라인이 쓰는 세트 자리에 정한 세트가 없거나 레이아웃이 다르면 알리고 건너뜁니다.
        void draw(const Mesh* mesh, uint32_t first = 0, uint32_t count = 0,
                  const Mesh* instances = nullptr, uint32_t firstInstance = 0, uint32_t instanceCount = 1);
        /// 요소 하나를 위 원시 함수들로 풀어 기록합니다(DrawItem 주석의 규칙).
        void record(const DrawItem& item);
    };

    // =====================================================================
    // 기록 콜백
    // =====================================================================

    /// 노드가 패스를 연 뒤 부르는 기록 콜백. 노드는 이것을 가리키기만 하고 소유하지 않습니다.
    /// record 안에서 pass 의 원시 함수나 record(DrawItem) 로 그리기를 기록합니다. 아무것도 기록하지 않으면 지우기·저장만 하는 패스입니다.
    class PassRecorder {
    public:
        virtual ~PassRecorder() = default;
        virtual void record(RenderPass& pass) = 0;
    };

    // =====================================================================
    // 패스 노드
    // =====================================================================

    /// 오프스크린 패스 하나를 기록·제출하는 빌트인 노드. 패스의 참조를 쥐고 기록 콜백을 가리킵니다.
    /// 실행 순서와 노드 사이 동기화는 GfxGraph 의 선행 연결이 정합니다.
    class PassGraph : public GfxGraph {
    public:
        explicit PassGraph(RenderPass pass, PassRecorder* recorder = nullptr);
        ~PassGraph() override;

        const RenderPass& getPass() const noexcept { return pass; }
        /// 크기를 바꿀 때 등: 새로 만든 패스로 갈아 끼웁니다(다음 실행부터).
        void setPass(RenderPass pass);
        PassRecorder* getRecorder() const noexcept { return recorder; }
        void setRecorder(PassRecorder* recorder) noexcept { this->recorder = recorder; }

        /// 일회성 복사 요청(spec-04n (가)): 이 노드가 다음에 돌 때 기록 끝(패스를 닫은 뒤)에 색 타깃 colorIndex 의 (x, y) 부터
        /// target 크기만큼을 target 으로 복사합니다. 다음 실행이 요청을 소비하고, 노드가 돌지 않으면 그다음 실행까지 남습니다.
        /// 여러 번 부르면 부른 순서대로 다 합니다. 타깃·받는 쪽이 맞지 않으면 그 실행에서 알리고 건너뜁니다(TransferPass::copyColor 와 같은 검사).
        /// 같은 노드에 복사 노드를 따로 거는 것보다 노드와 배리어가 하나 덜 듭니다. tick 전용.
        void copyColorAfter(uint32_t colorIndex, const CopyTarget& target, uint32_t x = 0, uint32_t y = 0);
        /// 깊이 타깃의 일회성 복사(copyColorAfter 와 같은 규칙).
        void copyDepthAfter(const CopyTarget& target, uint32_t x = 0, uint32_t y = 0);

    protected:
        /// 슬롯 펜스 대기 → 명령 버퍼 열기 → 선행 노드가 쓴 것에 대한 배리어 → 패스 시작 → recorder->record → 패스 끝
        /// → 일회성 복사 요청 → 제출. 링크된 백엔드의 번역 단위가 정의합니다.
        void execute() override;

        /// copyColorAfter·copyDepthAfter 로 쌓인 요청. execute 가 소비하고 비웁니다.
        std::vector<detail::PassCopyRequest> copyRequests;

    private:
        RenderPass pass;
        PassRecorder* recorder;
    };

    // =====================================================================
    // 컴퓨트
    // =====================================================================

    /// 컴퓨트 노드가 기록 콜백에 주는 기록 원시 함수. 핸들이 아니고, ComputeRecorder::record 를 부르는 동안에만 유효합니다.
    ///
    /// 위험(hazard): 한 노드 안에서 디스패치 A 가 쓴 저장 리소스를 뒤의 디스패치 B 가 읽거나 쓰면 그 사이에 memoryBarrier 를 직접 부릅니다.
    /// 엔진은 짐작해 치지 않으므로 빠뜨리면 결과가 정해지지 않습니다(백엔드·장치마다 다를 수 있음).
    /// 노드 사이는 노드가 맡습니다: 노드 끝에서 이 노드가 쓰는 자리에 묶었던 저장 리소스를 다른 노드가 읽을 수 있는 상태로 넘깁니다
    /// (선행 연결 GfxGraph::setPredecessor 로 순서만 정하면 됨).
    class ComputePass {
    public:
        ComputePass(const ComputePass&) = delete;
        ComputePass& operator=(const ComputePass&) = delete;

        /// 같은 파이프라인이면 생략합니다.
        void bindPipeline(const ComputePipeline& pipeline);
        /// RenderPass::bindSet 과 같습니다(다음 디스패치 직전에 지금 파이프라인이 선언한 자리만 묶음).
        void bindSet(uint32_t slot, const ShaderResourceSet& set, const uint32_t* dynamicIndices = nullptr, uint32_t dynamicIndexCount = 0);
        /// RenderPass::push 와 같습니다.
        void push(const void* data, uint32_t size, uint32_t offset = 0);
        /// 작업 묶음(셰이더의 local_size) x × y × z 개. 축마다 장치 한도를 넘거나 0 이면 알리고 건너뜁니다.
        /// 파이프라인을 묶기 전이거나 쓰는 세트 자리에 정한 세트가 없으면 알리고 건너뜁니다.
        void dispatch(uint32_t x, uint32_t y = 1, uint32_t z = 1);
        /// 앞 디스패치들의 저장 리소스 쓰기를 뒤 디스패치가 보게 합니다(위 위험 절).
        void memoryBarrier();

    private:
        friend class ComputeGraph;
        friend class GfxLowLevel;
        explicit ComputePass(void* state) noexcept : state(state) {}
        void* state;   // 백엔드의 기록 상태
    };

    /// 컴퓨트 노드가 부르는 기록 콜백. 노드는 가리키기만 하고 소유하지 않습니다. 아무것도 기록하지 않으면 빈 노드입니다.
    class ComputeRecorder {
    public:
        virtual ~ComputeRecorder() = default;
        virtual void record(ComputePass& pass) = 0;
    };

    /// 컴퓨트 디스패치를 기록·제출하는 빌트인 노드(PassGraph 꼴). 실행 순서와 노드 사이 동기화는 선행 연결이 정합니다.
    /// COMPUTE 가 없는 백엔드(GLES 3.0·WebGL)에서는 콜백을 부르지 않습니다.
    class ComputeGraph : public GfxGraph {
    public:
        explicit ComputeGraph(ComputeRecorder* recorder = nullptr);
        ~ComputeGraph() override;

        ComputeRecorder* getRecorder() const noexcept { return recorder; }
        void setRecorder(ComputeRecorder* recorder) noexcept { this->recorder = recorder; }

    protected:
        /// 슬롯 펜스 대기 → 명령 버퍼 열기 → recorder->record → 쓴 저장 리소스를 읽을 수 있게 넘김 → 제출.
        /// 링크된 백엔드의 번역 단위가 정의합니다.
        void execute() override;

    private:
        ComputeRecorder* recorder;
    };

    // =====================================================================
    // 복사 노드 (spec-04n G8 (나))
    // =====================================================================

    /// 복사 노드가 기록 콜백에 주는 원시 함수. 핸들이 아니고, TransferRecorder::record 를 부르는 동안에만 유효합니다.
    /// 복사마다 받는 쪽 크기만큼(버퍼는 그 바이트 수)을 원본의 (x, y)(버퍼는 offset)부터 옮깁니다. 원본을 쓴 노드는 윗단이
    /// 선행으로 겁니다(GfxGraph::setPredecessor). 한 노드 안의 복사끼리는 엔진이 순서를 맞춥니다(앞 복사가 받은 것을 뒤 복사가 덮어씀).
    /// 원본이 맞지 않으면(copySource 표시 없음, 포맷·크기 다름, 범위 밖) 알리고 건너뜁니다.
    class TransferPass {
    public:
        TransferPass(const TransferPass&) = delete;
        TransferPass& operator=(const TransferPass&) = delete;

        /// 패스 색 타깃 colorIndex(copySource 표시). 받는 쪽은 그 타깃으로 만든 것(createColorCopyTarget)과 같은 포맷이어야 합니다.
        void copyColor(const RenderPass& pass, uint32_t colorIndex, const CopyTarget& target, uint32_t x = 0, uint32_t y = 0);
        /// 패스 깊이 타깃(copySource 표시). 받는 쪽은 createDepthCopyTarget 으로 만든 것입니다.
        void copyDepth(const RenderPass& pass, const CopyTarget& target, uint32_t x = 0, uint32_t y = 0);
        /// 저장 텍스처.
        void copy(const Texture& texture, const CopyTarget& target, uint32_t x = 0, uint32_t y = 0);
        /// 저장 버퍼의 [offset, offset + target.size()) 바이트(offset 은 4 의 배수).
        void copy(const StorageBuffer& buffer, const CopyTarget& target, uint64_t offset = 0);

    private:
        friend class TransferGraph;
        friend class GfxLowLevel;
        explicit TransferPass(void* state) noexcept : state(state) {}
        void* state;   // 백엔드의 기록 상태
    };

    /// 복사 노드가 부르는 기록 콜백. 노드는 가리키기만 하고 소유하지 않습니다. 아무것도 기록하지 않으면 빈 노드입니다.
    class TransferRecorder {
    public:
        virtual ~TransferRecorder() = default;
        virtual void record(TransferPass& pass) = 0;
    };

    /// 복사를 기록·제출하는 빌트인 노드(ComputeGraph 꼴). 실행 순서와 노드 사이 동기화는 선행 연결이 정합니다.
    /// 병렬 표시(setParallel)는 받지만 무시하고 늘 직렬로 기록합니다(기록이 가벼움). 컴퓨트가 없는 백엔드에서도 돕니다.
    class TransferGraph : public GfxGraph {
    public:
        explicit TransferGraph(TransferRecorder* recorder = nullptr);
        ~TransferGraph() override;

        TransferRecorder* getRecorder() const noexcept { return recorder; }
        void setRecorder(TransferRecorder* recorder) noexcept { this->recorder = recorder; }

    protected:
        /// 슬롯 펜스 대기 → 명령 버퍼 열기 → 앞선 쓰기를 복사가 보게 하는 배리어 → recorder->record → 받은 것을 뒤 노드가 읽게 넘김 → 제출.
        /// 링크된 백엔드의 번역 단위가 정의합니다.
        void execute() override;

    private:
        TransferRecorder* recorder;
    };
}

#undef YR_GFX_HANDLE_BODY

#endif
