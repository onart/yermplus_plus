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

    /// 표본 수 > 1 인 패스의 색 타깃을 단일 표본 결과로 resolve 하는 법(spec-04q G9b).
    enum class ColorResolve : uint32_t {
        /// 표본 평균(고정 기능). 색 타깃용 기본.
        AVERAGE,
        /// 표본 0 그대로(셰이더 resolve). 법선·모션 벡터·물체 번호 같은 데이터 타깃용 — 평균하면 틀린 값이 됩니다.
        /// GfxFeature::COLOR_RESOLVE_SAMPLE_ZERO 가 거짓이면 패스 만들기가 UNSUPPORTED(RESOLVE_MODE)입니다.
        SAMPLE_ZERO,
    };

    /// 표본 수 > 1 인 패스의 깊이 타깃을 단일 표본 결과로 resolve 하는 법(spec-04q G9b). 역 Z 라 가까운 쪽이 저장 깊이의 최대입니다.
    enum class DepthResolve : uint32_t {
        /// 표본 가운데 가장 가까운 깊이(저장값 최대). 기본 — 배치·가림 쪽이 보통 이것을 원합니다.
        NEAREST,
        /// 표본 0. 어느 백엔드든 됩니다(GLES 3.0·WebGL2 는 blit 이라 구현이 고른 표본 하나).
        SAMPLE_ZERO,
        /// 표본 가운데 가장 먼 깊이(저장값 최소).
        FARTHEST,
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
        /// stencilSampledAfter 로 만든 깊이 타깃의 스텐실 면(spec-38 GB④ — utexture2D, texelFetch(...).r 이 스텐실). 깊이 텍스처 타깃이면
        /// 그 텍스처의 Texture::stencil(). 아니면 빈 핸들.
        Texture stencilTarget() const;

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
        /// 세트 자리 slot 에 자원 표를 정합니다(spec-34 IBc, 셰이더의 YR_TEXTURE_TABLE(slot, 0, name)). 묶는 때·생략 규칙은 bindSet 과 같고, 그 자리의
        /// 세트를 갈아 끼웁니다(뒤에 같은 자리 bindSet 을 부르면 세트로 돌아감). 그리기는 그때 표의 내용(지금 사본)을 읽습니다 — 기록 뒤에 바꾼 칸은
        /// 다음 제출부터. 파이프라인이 그 자리를 표로 선언하지 않았으면 알리고 건너뜁니다.
        void bindTable(uint32_t slot, const TextureTable& table);
        /// push 상수 [offset, offset + size). 파이프라인을 묶은 뒤에 부르고, 오프셋·크기는 4 의 배수입니다.
        /// 지금 파이프라인의 push 크기를 넘으면 알림 후 무시. push 크기가 다른 파이프라인으로 바꾸면 값이 남지 않으니 다시 부릅니다.
        void push(const void* data, uint32_t size, uint32_t offset = 0);
        /// 그리기. mesh 가 nullptr 이면 널 메시(count 개 정점). count 0 은 메시 전체(first 부터). 같은 메시면 다시 묶지 않습니다.
        /// 인스턴스 메시가 있으면 instanceCount 0 은 그 전체입니다. 메시 간격·흐름이 파이프라인과 다르거나 범위를 넘으면 알리고 건너뜁니다.
        /// 파이프라인을 묶기 전이거나 널 메시에 count 0 이면 그리지 않고 YR_DEBUG_ALERT 로 알립니다.
        /// 파이프라인이 쓰는 세트 자리에 정한 세트가 없거나 레이아웃이 다르면 알리고 건너뜁니다.
        void draw(const Mesh* mesh, uint32_t first = 0, uint32_t count = 0,
                  const Mesh* instances = nullptr, uint32_t firstInstance = 0, uint32_t instanceCount = 1);
        /// 간접 그리기(spec-34 IBa·IBb): 범위·인스턴스 수를 저장 버퍼 args(StorageBufferCreationOptions::indirect)의 바이트 offset 에서 읽습니다.
        /// mesh 에 인덱스가 있으면 DrawIndexedIndirectArgs, 없거나 널 메시면 DrawIndirectArgs 입니다. 메시·세트·파이프라인 검사는 draw 와 같고,
        /// 인자 값(범위)은 엔진이 보지 않습니다(GPU 가 쓴 값이라) — 메시를 넘는 범위는 백엔드마다 결과가 다릅니다. drawCount 개(1 ~
        /// GfxLimits::maxDrawIndirectCount, 0 은 아무것도 안 함)를 stride 바이트 간격(0 은 구조체 크기, 4 의 배수이고 구조체 크기 이상)으로 읽습니다.
        /// GfxFeature::MULTI_DRAW_INDIRECT 가 거짓이면 백엔드가 하나씩 부릅니다(결과 같음, CPU 비용만). 인자의 firstInstance 가 0 이 아니면
        /// GfxFeature::INDIRECT_FIRST_INSTANCE 가 있어야 합니다 — 없으면 결과가 정해지지 않습니다(엔진은 GPU 가 쓴 값을 보지 못함, 고르는 것은
        /// 쓰는 쪽). offset 은 4 의 배수이고, 동적 버퍼는 칸 간격(GfxLimits::minStorageBufferOffsetAlignment 로 올린 칸 크기) × 칸 번호를 더해
        /// 칸을 고릅니다. args 가 간접 용도가 아니거나 범위를 넘으면 알리고 건너뜁니다. 간접이 없는 백엔드(GLES 3.0·WebGL2 — 저장 버퍼가 없음)는
        /// 알리고 건너뜁니다. 같은 패스 노드에서 args 를 세트(셰이더 읽기)로도 읽지 않습니다(D3D12 는 노드 안에서 버퍼 상태를 따라가지 않고 첫
        /// 접근의 암묵 승격에 맡겨, 셰이더 읽기로 먼저 승격되면 간접 읽기 상태가 맞지 않음).
        void drawIndirect(const Mesh* mesh, const StorageBuffer& args, uint32_t offset = 0, uint32_t drawCount = 1, uint32_t stride = 0,
                          const Mesh* instances = nullptr);
        /// 개수 버퍼 간접 그리기(spec-34 IBb): drawIndirect 와 같고, 그릴 수를 저장 버퍼 count(간접 용도)의 바이트 countOffset 에 있는 uint 하나에서
        /// 읽어 min(그 값, maxDrawCount) 개를 그립니다. GfxFeature::DRAW_INDIRECT_COUNT 가 거짓이면 count 를 보지 않고 늘 maxDrawCount 개를
        /// 부르므로, 쓰는 쪽이 안 쓰는 칸의 instanceCount 를 0 으로 채웁니다(엔진은 짐작해 지우지 않음, spec-34 축 3). countOffset 은 4 의 배수.
        /// count 도 args 와 같이 같은 패스 노드에서 세트로 읽지 않습니다.
        void drawIndirectCount(const Mesh* mesh, const StorageBuffer& args, uint32_t offset, const StorageBuffer& count, uint32_t countOffset,
                               uint32_t maxDrawCount, uint32_t stride = 0, const Mesh* instances = nullptr);
        /// 요소 하나를 위 원시 함수들로 풀어 기록합니다(DrawItem 주석의 규칙).
        void record(const DrawItem& item);
        /// GPU 측정 구간(spec-29 GT, 기록 중에만). 같은 패스 안에서 begin·end 짝으로, 겹쳐 열 수 있습니다(안쪽부터 닫음). 이름은 측정 줄에
        /// "<노드 이름>/<이름>" 으로 묶입니다. 측정이 꺼졌거나 이 백엔드가 아직 못 재면 아무것도 하지 않습니다. 짝 없는 end 는 무시.
        /// 수명으로 여닫으려면 GpuScope(yr_gpu_profile.h). 빌드 스위치 YR_GPU_PROFILE 이 꺼지면 noop.
#if YR_GPU_PROFILE
        void beginGpuScope(const char* name);
        void endGpuScope();
#else
        void beginGpuScope(const char*) {}
        void endGpuScope() {}
#endif
    };

    struct RenderPassCreationOptions {
        /// 타깃 크기. 화면 패스(PresentGraph::setPassOptions)에서는 무시하고 스왑체인 크기를 씁니다.
        uint32_t width = 0;
        uint32_t height = 0;
        /// 표본 수(MSAA, spec-04q G9a·G9b) 1·2·4·8. 색·깊이 타깃 모두 이 수이고(섞인 수는 없음) targetLayout().samples 가 됩니다.
        /// 1 밖이면 타깃마다 MSAA 본체와 단일 표본 결과가 짝이고, 패스 끝에 결과로 resolve 합니다(타깃의 resolve 모드). store·sampledAfter·
        /// copySource·colorTarget·depthTarget·복사는 모두 결과를 가리킵니다.
        ///   색: 결과가 늘 있습니다. 깊이: store STORE·sampledAfter·copySource 가운데 하나가 있을 때만 결과를 두고 resolve 합니다.
        ///   본체는 keepSamples 가 없으면 패스 안에서만 삽니다(Vulkan 지연 할당, GLES·WebGL 은 버림 표시).
        ///   LoadOp::LOAD 는 본체가 남아 있을 때만 받습니다: 자기 본체면 keepSamples, shareFrom 으로 빌린 본체면 원본의 keepSamples
        ///   (아니면 UNSUPPORTED, MULTISAMPLE_TARGET).
        /// 포맷마다 Graphics::supportsFormat(f, COLOR_TARGET·DEPTH_TARGET, sampleCount) 가 참이어야 합니다(UNSUPPORTED, MULTISAMPLE·FORMAT_MULTISAMPLE).
        /// 그 밖의 값은 INVALID_ARGUMENT. 화면 패스(PresentGraph::setPassOptions)도 이 칸을 씁니다(스왑체인으로 평균 resolve). 화면 패스는
        /// MSAA 에서 LOAD·깊이 결과를 받지 않고 shareFrom·keepSamples·색 SAMPLE_ZERO 를 늘 받지 않습니다 — 다른 잘못된 구성처럼 알리고 고쳐
        /// 그립니다(그 칸을 무시, 깊이는 없이).
        uint32_t sampleCount = 1;

        // 타깃 공유(shareFrom, spec-04q G9b): 다른 오프스크린 패스의 타깃을 빌려 이어 그립니다(깊이 선행 패스 → 주 패스의 깊이 LOAD 등).
        //   빌리는 것은 그리는 면입니다 — 표본 1 이면 타깃 이미지 그대로, 표본 > 1 이면 MSAA 본체(원본이 keepSamples 로 만든 것만)이고
        //   그때 결과(단일 표본)는 이 패스 것입니다. 크기·표본 수·포맷이 원본과 같아야 합니다. 표본 1 의 이미지 용도는 원본이 정하므로
        //   이 패스의 sampledAfter·copySource 는 원본이 켠 것만 켤 수 있습니다. 원본이 빈 핸들·화면 패스·사슬 서브패스이거나 그 타깃이
        //   없거나 위 조건이 맞지 않으면 INVALID_ARGUMENT·SHARED_TARGET 입니다.
        //   원본 핸들은 만들 때만 읽습니다(이 패스가 이미지 참조를 쥐므로 원본을 놓아도 됨). 공유한 이미지의 상태(레이아웃)는 이미지가
        //   따라가므로, 같은 이미지를 쓰는 노드 사이의 순서는 선행 연결(GfxGraph::setPredecessor)로 정합니다.
        //   load·clear·store·resolve·keepSamples 는 패스마다 따로입니다.

        struct ColorTarget {
            /// NONE 이면 이 칸 없음. 앞에서부터 빈칸 없이 채웁니다. 화면 패스의 color[0] 은 스왑체인이라 포맷을 무시합니다.
            TextureFormat format = TextureFormat::NONE;
            LoadOp load = LoadOp::CLEAR;
            float clear[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            /// 정수 포맷(R32_UINT·R32_SINT·RG32_UINT·RGBA32_UINT, spec-04r G10c)의 지우기 값. 그 포맷이면 clear 대신 이것을 씁니다(R32_SINT 는 비트 그대로,
            /// 쓰지 않는 성분은 무시). 값은 2^24 를 넘어도 그대로 들어갑니다.
            uint32_t clearUint[4] = { 0, 0, 0, 0 };
            StoreOp store = StoreOp::STORE;
            /// 끝나면 셰이더가 읽음: 패스가 끝날 때 셰이더 읽기 레이아웃으로 넘겨 두므로, 받는 노드는 colorTarget(i) 를 세트에 넣어 읽기만 하면 됩니다.
            /// 만들 때부터 그 레이아웃이라(내용은 정해지지 않음) 패스 노드가 아직 돌지 않았어도 읽을 수 있습니다.
            /// 같은 패스 안에서 자기 타깃을 읽는 세트는 그리기 때 알리고 건너뜁니다.
            bool sampledAfter = false;
            /// 복사·읽기(G5)의 원본으로 씀. 타깃 이미지의 용도는 이 두 표시로 정해집니다.
            bool copySource = false;
            /// 표본 수 > 1 에서 결과로 resolve 하는 법. 표본 1 이면 무시합니다.
            ColorResolve resolve = ColorResolve::AVERAGE;
            /// 표본 수 > 1 에서 MSAA 본체를 패스 끝에 남깁니다(본체만큼 메모리를 늘 잡음). 다음 실행이나 shareFrom 으로 빌린 패스가 LOAD 로
            /// 표본을 이어받습니다. 표본 1 이면 무시합니다.
            bool keepSamples = false;
            /// 비어 있지 않으면 그 패스의 색 타깃 shareIndex 를 빌립니다(위 타깃 공유 절).
            RenderPass shareFrom;
            uint32_t shareIndex = 0;
            /// 비어 있지 않으면 패스가 이미지를 만들지 않고 이 텍스처의 (layer, mip) 하나에 그립니다(아래 텍스처 타깃 절).
            Texture texture;
            /// 큐브는 면 번호(+X, -X, +Y, -Y, +Z, -Z = 0~5), 2D 배열은 층, 2D 는 0.
            uint32_t layer = 0;
            uint32_t mip = 0;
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
            /// 스텐실 면도 패스가 끝난 뒤 셰이더가 읽음(spec-38 GB④, 준고급 GfxFeature::STENCIL_SAMPLING — 없으면 UNSUPPORTED·STENCIL_SAMPLING).
            /// sampledAfter 와 따로이고 RenderPass::stencilTarget() 으로 꺼냅니다. D24_UNORM_S8_UINT 만(아니면 INVALID_ARGUMENT), 표본 수 1 만,
            /// 사슬 첨부에는 못 씀(UNSUPPORTED·STENCIL_SAMPLING). 깊이 텍스처 타깃(texture)이면 그 텍스처가 stencilSampledAfter 로 만들어졌어야
            /// 합니다(INVALID_ARGUMENT·TEXTURE_TARGET). shareFrom 으로 빌리면 원본도 이 표시로 만들었어야 합니다(SHARED_TARGET). 화면 패스는 무시하고 알립니다.
            bool stencilSampledAfter = false;
            bool copySource = false;
            /// 표본 수 > 1 에서 깊이 결과(store STORE·sampledAfter·copySource 가운데 하나가 있을 때)로 resolve 하는 법. 스텐실은 resolve 하지
            /// 않습니다(결과의 스텐실은 정해지지 않음). NEAREST·FARTHEST 는 GfxFeature::DEPTH_RESOLVE_MODES 가 참이어야 합니다(아니면
            /// UNSUPPORTED, RESOLVE_MODE — 엔진이 SAMPLE_ZERO 로 내리지 않음). 결과가 없거나 표본 1 이면 무시합니다.
            DepthResolve resolve = DepthResolve::NEAREST;
            /// ColorTarget::keepSamples 와 같음.
            bool keepSamples = false;
            /// 비어 있지 않으면 그 패스의 깊이 타깃을 빌립니다(위 타깃 공유 절).
            RenderPass shareFrom;
            /// ColorTarget::texture·layer·mip 과 같음(깊이 포맷 renderTarget 텍스처).
            Texture texture;
            uint32_t layer = 0;
            uint32_t mip = 0;
        } depth;

        // 텍스처 타깃(spec-38 GB①): 칸의 texture 를 주면 패스는 그 칸의 이미지를 만들지 않고, TextureCreationOptions::renderTarget 으로 만든
        //   텍스처의 (layer, mip) 하나를 첨부로 씁니다(큐브 면·배열 층·밉 수준에 그리기 — 반사 프로브·그림자 큐브·밉 체인).
        //   - 칸의 format 은 그 텍스처의 포맷과 같아야 하고, 패스 크기는 그 밉의 크기(max(1, w >> mip) × max(1, h >> mip))여야 합니다
        //     (다르면 INVALID_ARGUMENT·TARGET_SIZE). 표본 수는 1 만, copySource·keepSamples·shareFrom 과 함께 쓰지 못하고, 사슬 첨부에는 줄 수
        //     없습니다(INVALID_ARGUMENT·TEXTURE_TARGET). 화면 패스는 무시하고 알립니다(shareFrom 과 같음).
        //   - sampledAfter 는 보지 않습니다: 텍스처 타깃은 패스가 끝나면 늘 셰이더 읽기 상태로 돌아가고, colorTarget(i)·depthTarget() 은 그
        //     텍스처를 돌려줍니다. 텍스처 하나의 서로 다른 (layer, mip) 을 패스 여럿이 그려도 되고, 같은 패스 안에서 그 텍스처를 읽는 세트는
        //     그리기 때 알리고 건너뜁니다(밉 m - 1 을 읽어 밉 m 에 그리는 것도 — 패스 밖에서 하나씩).
        //   - 텍스처 타깃을 가진 패스의 노드는 병렬 표시가 있어도 직렬로 기록합니다. 노드 사이 순서는 선행 연결(GfxGraph::setPredecessor)입니다.
        //   - LOAD 는 그 (layer, mip) 의 이전 내용을 이어받습니다.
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
        Array<detail::PassCopyRequest> copyRequests;

    private:
        RenderPass pass;
        PassRecorder* recorder;
    };

    // =====================================================================
    // 렌더 패스 사슬 (spec-06f S7a)
    // =====================================================================
    //
    // 같은 크기의 패스 여럿을 "앞 서브패스가 쓴 첨부를 같은 픽셀에서만 읽음"으로 잇는 묶음입니다. 사슬이 첨부와 서브패스마다의 첨부 선택을
    // 정의하고, 서브패스 노드(SubpassGraph)는 (사슬, 번호)만 듭니다 — 노드는 다른 노드를 가리키지 않습니다.
    //   엮임(supports(SUBPASS)): Vulkan 은 렌더 패스 하나(서브패스 + 입력 첨부, 서브패스마다 보조 명령 버퍼), GLES3 는 framebuffer fetch 가
    //       있으면 FBO 하나(서브패스가 쓰지 않는 첨부는 쓰기 마스크 0). 사슬 안에서만 쓰는 첨부는 타일 메모리에만 있을 수 있습니다.
    //   폴백(그 밖): 첨부는 텍스처이고 서브패스마다 패스 하나입니다. 입력은 같은 픽셀의 텍스처 읽기가 됩니다.
    //   노드·기록 콜백·셰이더 원천(YR_INPUT_ATTACHMENTS·YR_INPUT_ATTACHMENT_LOAD, 깊이는 YR_INPUT_DEPTH·YR_INPUT_DEPTH_LOAD)은 어느 쪽이든 같습니다.
    //   깊이 입력(SubpassDepth::INPUT)은 framebuffer fetch 로 읽지 못하므로 그 사슬은 GLES3 에서도 폴백입니다.
    // 번호: 색 첨부 칸 번호 a 가 셰이더의 출력 location 이자 YR_INPUT_ATTACHMENT_LOAD(a) 의 번호입니다(빈 칸 허용). 서브패스 k 의
    //   파이프라인은 pass(k).targetLayout() 으로 만듭니다(칸 a 에 그 서브패스가 쓰는 첨부의 포맷, 나머지 NONE).
    // 순서: 서브패스 k 노드는 k − 1 노드 바로 뒤에 돌아야 합니다. 선행 연결은 윗단이 겁니다(GfxGraph::setPredecessor). 엔진은 실행 때 어긋나면
    //   로그로 알립니다(LOGWITH — Debug 에서도 멈추지 않음): 번호를 건너뜀, 사이에 다른 노드가 돎, 프레임이 끝날 때 일부만 돎. 어긋난 노드는 건너뛰고, 열려 있던 사슬은
    //   남은 서브패스를 빈 채로 닫아 냅니다.

    /// 서브패스가 사슬의 깊이 첨부를 어떻게 쓰는지.
    enum class SubpassDepth : uint32_t {
        /// 깊이 없이 그림.
        NONE,
        /// 깊이 시험·쓰기(파이프라인의 깊이 쓰기를 따름).
        READ_WRITE,
        /// 깊이 시험만. 파이프라인이 깊이를 쓰면 MISMATCH(SUBPASS).
        READ_ONLY,
        /// 깊이를 시험·쓰기 없이 입력으로만 읽음(spec-06f S7c). 앞 서브패스가 깊이를 썼거나 깊이 load 가 LOAD 여야 합니다. 셰이더는
        /// YR_INPUT_DEPTH(set) 로 선언하고 YR_INPUT_DEPTH_LOAD() 로 그 픽셀의 깊이(0~1, 역 Z)를 읽습니다. 세트의 입력 첨부 배열에서는
        /// 색 입력들 뒤 마지막 칸입니다(inputMask 의 비트 수 + 1 개). 그 서브패스의 배치에는 깊이가 없습니다(파이프라인 깊이 시험 없음).
        INPUT,
    };

    struct RenderPassChainCreationOptions {
        static constexpr uint32_t MAX_SUBPASSES = 8;

        uint32_t width = 0;
        uint32_t height = 0;
        /// 사슬의 첨부. 색은 칸 번호가 곧 첨부 번호라 빈 칸(NONE)이 있어도 됩니다. load 는 사슬 처음, store 는 사슬 끝에 적용합니다.
        /// sampledAfter·copySource 는 사슬이 끝난 뒤의 쓰임입니다(사슬 안의 읽기는 입력이라 표시가 필요 없음). store DISCARD 이고 두 표시가
        /// 없는 첨부는 사슬 안에서만 쓰는 것이라 엮인 백엔드에서 지연 할당(타일 메모리)일 수 있습니다.
        RenderPassCreationOptions::ColorTarget color[TargetLayout::MAX_COLOR_TARGETS];
        RenderPassCreationOptions::DepthTarget depth;

        struct Subpass {
            /// 이 서브패스가 쓰는 색 첨부(비트 a = 첨부 a). 깊이도 없으면 0 일 수 없습니다.
            uint32_t colorMask = 0;
            /// 입력으로 읽는 색 첨부. colorMask 와 겹치면 안 되고, 앞 서브패스가 썼거나 load 가 LOAD 인 첨부여야 합니다.
            uint32_t inputMask = 0;
            SubpassDepth depth = SubpassDepth::NONE;
        } subpasses[MAX_SUBPASSES];
        /// 1 ~ MAX_SUBPASSES.
        uint32_t subpassCount = 0;
        /// 표본 수(spec-04q G9c) 1·2·4·8 — 모든 첨부·서브패스가 이 수(RenderPassCreationOptions::sampleCount 와 같은 규칙). 1 밖이면:
        ///   첨부는 다중 표본이고, store STORE·sampledAfter·copySource 가 있는 색 첨부는 그것을 마지막으로 쓰는 서브패스 끝에 단일 표본 결과로
        ///   resolve 합니다(colorTarget 은 결과 — ColorResolve::AVERAGE 만, SAMPLE_ZERO 는 UNSUPPORTED·RESOLVE_MODE). 깊이 결과(store STORE·
        ///   sampledAfter·copySource)와 keepSamples 는 아직 없음(UNSUPPORTED·MULTISAMPLE_TARGET).
        ///   입력을 읽는 서브패스의 조각 셰이더는 #pragma yr_input_multisample 판이어야 하고(표본마다 돎), 표본 1 사슬에는 그 판을 못 씁니다
        ///   (파이프라인 MISMATCH·INPUT_ATTACHMENTS). GfxFeature::CHAIN_MULTISAMPLE 이 거짓이면 UNSUPPORTED·CHAIN_MULTISAMPLE.
        uint32_t sampleCount = 1;
    };

    namespace detail {
        /// ChainLayout::Subpass::inputMask 에서 깊이 입력(SubpassDepth::INPUT)의 비트. 셰이더 컨테이너의 입력 첨부 마스크와 같은 자리입니다
        /// (yr_shader_format.h 의 SHADER_INPUT_DEPTH_BIT).
        constexpr uint32_t CHAIN_INPUT_DEPTH_BIT = 1u << TargetLayout::MAX_COLOR_TARGETS;

        /// 사슬의 배치(첨부 포맷 + 서브패스 구성). 파이프라인이 TargetLayout::chain 번호로 가리킵니다. 같은 내용이면 같은 번호입니다
        /// (yr_gfx_pass.cpp 의 표, 프로세스 수명, tick 전용).
        class ChainLayout {
        public:
            TextureFormat color[TargetLayout::MAX_COLOR_TARGETS] = {};
            TextureFormat depth = TextureFormat::NONE;
            uint32_t subpassCount = 0;
            struct Subpass {
                uint32_t colorMask = 0;
                /// 옵션의 inputMask 에 깊이 입력이면 CHAIN_INPUT_DEPTH_BIT 를 더한 것(셰이더 마스크와 견줌).
                uint32_t inputMask = 0;
                SubpassDepth depth = SubpassDepth::NONE;
            } subpasses[RenderPassChainCreationOptions::MAX_SUBPASSES];
            /// 표본 수(옵션의 sampleCount).
            uint32_t samples = 1;
            /// 표본 > 1 에서 단일 표본 결과로 resolve 하는 색 첨부(비트 a — store STORE·sampledAfter·copySource). 표본 1 이면 0.
            /// Vulkan 은 서브패스의 resolve 첨부라 호환 구조에 듭니다.
            uint32_t resolveMask = 0;

            /// 옵션의 구성 검사(포맷 지원은 백엔드 몫): 크기, 서브패스 수, 마스크가 있는 첨부만 가리킴, 쓰기·입력 겹침, 입력은 앞에서 썼거나 LOAD,
            /// 깊이를 쓰는 서브패스면 깊이 첨부가 있음, 깊이 입력은 앞에서 깊이를 썼거나 LOAD, 서브패스마다 쓰는 것이 있음, 표본 수 1·2·4·8. 틀리면 false(INVALID_ARGUMENT).
            static bool build(const RenderPassChainCreationOptions& o, ChainLayout* out);
            /// 표에 넣고 번호(1 부터)를 돌려줍니다. 같은 내용이 있으면 그 번호.
            static uint32_t intern(const ChainLayout& layout);
            /// 번호의 배치. 없으면 nullptr.
            static const ChainLayout* find(uint32_t id);
            /// 서브패스 k 의 파이프라인 배치.
            TargetLayout targetLayout(uint32_t id, uint32_t subpass) const;

            bool operator==(const ChainLayout& o) const;
        };
    }

    /// 렌더 패스 사슬. 첨부 이미지까지 만듭니다. 크기를 바꾸려면 새로 만듭니다(노드는 SubpassGraph::setChain).
    class RenderPassChain : public detail::GfxHandle<RenderPassChain> {
        YR_GFX_HANDLE_BODY(RenderPassChain)
    public:
        uint32_t width() const;
        uint32_t height() const;
        uint32_t subpassCount() const;
        /// 서브패스 k 의 패스. targetLayout() 은 그 서브패스의 배치(파이프라인 생성에), 기록 콜백이 받는 패스가 이것입니다.
        /// colorTarget·depthTarget 은 사슬의 것과 같습니다. 범위 밖이면 빈 핸들.
        RenderPass pass(uint32_t subpass) const;
        /// sampledAfter 로 만든 색 첨부 i·깊이 첨부(사슬이 끝난 뒤 세트에 넣어 읽음). 아니면 빈 핸들.
        Texture colorTarget(uint32_t i) const;
        Texture depthTarget() const;
        /// 렌더 패스 하나로 엮였는가(만들 때 고정). 거짓이면 폴백입니다. 보통 Graphics::supports(SUBPASS) 와 같습니다. GLES 는 기본으로 엮지 않고
        /// 시험용 YR_CHAIN_FETCH=1 일 때만 framebuffer fetch 로 엮으며, 깊이 입력 서브패스가 있으면 ARM_shader_framebuffer_fetch_depth_stencil 도
        /// 있어야 참이라 더 좁을 수 있습니다. 시험용 YR_CHAIN_UNMERGED=1 이면 Vulkan·GLES 모두 거짓.
        bool merged() const;
    };

    /// 사슬의 서브패스 하나를 기록하는 빌트인 노드. 기록 콜백은 chain.pass(subpass) 를 받습니다. 병렬 표시를 따릅니다
    /// (엮인 Vulkan 에서는 서브패스마다 보조 명령 버퍼라 사슬 안 노드끼리도 나란히 기록하고, 마지막 서브패스 노드가 엮어 냅니다).
    class SubpassGraph : public GfxGraph {
    public:
        SubpassGraph(RenderPassChain chain, uint32_t subpass, PassRecorder* recorder = nullptr);
        ~SubpassGraph() override;

        const RenderPassChain& getChain() const noexcept { return chain; }
        uint32_t getSubpass() const noexcept { return subpass; }
        /// 크기를 바꿀 때 등: 같은 구성으로 새로 만든 사슬로 갈아 끼웁니다(다음 실행부터, 사슬의 노드 전부를 같이 바꿈).
        void setChain(RenderPassChain chain);
        PassRecorder* getRecorder() const noexcept { return recorder; }
        void setRecorder(PassRecorder* recorder) noexcept { this->recorder = recorder; }

    protected:
        /// 순서 검사 → (엮임) 보조 명령 버퍼에 기록, 마지막 번호면 렌더 패스로 엮어 제출 / (폴백) 서브패스 하나를 패스로 기록·제출.
        /// 링크된 백엔드의 번역 단위가 정의합니다.
        void execute() override;

    private:
        RenderPassChain chain;
        uint32_t subpass;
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
        /// RenderPass::bindTable 과 같습니다(spec-34 IBc).
        void bindTable(uint32_t slot, const TextureTable& table);
        /// RenderPass::push 와 같습니다.
        void push(const void* data, uint32_t size, uint32_t offset = 0);
        /// 작업 묶음(셰이더의 local_size) x × y × z 개. 축마다 장치 한도를 넘거나 0 이면 알리고 건너뜁니다.
        /// 파이프라인을 묶기 전이거나 쓰는 세트 자리에 정한 세트가 없으면 알리고 건너뜁니다.
        void dispatch(uint32_t x, uint32_t y = 1, uint32_t z = 1);
        /// 간접 디스패치(spec-34 IBa): 작업 묶음 수를 저장 버퍼 args(간접 용도)의 바이트 offset 에서 DispatchIndirectArgs 로 읽습니다.
        /// 세트·파이프라인 검사는 dispatch 와 같고, 인자 값은 엔진이 보지 않습니다(0 이면 아무것도 돌지 않음, 장치 한도를 넘는 값은 정해지지 않음).
        /// offset 은 4 의 배수. args 는 앞 노드·CPU 가 쓴 것이거나, 이 노드 안 앞 디스패치가 쓴 것이면 그 사이에 memoryBarrier 를 칩니다
        /// (spec-34 IBe — 사용자 2026-11-29 계약 넓힘: 고르기가 인자를 쓰고 같은 노드에서 간접 디스패치).
        void dispatchIndirect(const StorageBuffer& args, uint32_t offset = 0);
        /// 앞 디스패치들의 저장 리소스 쓰기를 뒤 디스패치가 보게 합니다(위 위험 절). 뒤 dispatchIndirect 의 인자 읽기도 봅니다(spec-34 IBe).
        /// 가속 구조 빌드(build)도 같은 규칙입니다: 앞에서 빌드한 BLAS 를 뒤 TLAS 빌드가 읽거나, 빌드 결과를 뒤 디스패치가 읽으면 그 사이에 부릅니다.
        void memoryBarrier();
        /// 가속 구조를 빌드합니다(준고급 RAY_QUERY, yr_gfx_resource.h 의 가속 구조 절). BLAS 는 아직 빌드하지 않았을 때만, TLAS 는 인스턴스가
        /// 바뀐 뒤 처음일 때만 빌드하고 그 밖에는 아무것도 하지 않습니다. 빌드를 기록한 노드는 끝에서 결과를 뒤 노드의 셰이더 읽기에 넘깁니다.
        /// TLAS 의 인스턴스가 가리키는 BLAS 는 이 노드의 앞쪽 build(뒤에 memoryBarrier)나 앞선 노드에서 빌드되어 있어야 합니다(아니면 알리고 건너뜀).
        void build(const AccelerationStructure& structure);
        /// allowUpdate 로 만든 BLAS 를 메시의 지금 내용(앞 노드의 컴퓨트 쓰기 — 스키닝)에 맞춰 고칩니다(spec-58 AN4). 아직 빌드하지 않았거나
        /// rebuild 면 처음부터 빌드하고, 아니면 갱신(refit — 빠르지만 자세가 많이 바뀌면 훑기가 느려지니 가끔 rebuild). 같은 노드의 TLAS
        /// build 와 사이에 memoryBarrier 가 있어야 하고, 고친 BLAS 를 가리키는 TLAS 는 다음 build 가 다시 빌드합니다(인스턴스가 그대로여도).
        /// allowUpdate 가 아닌 BLAS·TLAS 는 알리고 건너뜁니다.
        void refit(const AccelerationStructure& bottomLevel, bool rebuild = false);
        /// 고정 메시 mesh 의 버퍼 한 벌(Mesh::byteLayout 배치, size 바이트)을 저장 버퍼 dst 의 [dstOffset, dstOffset + size) 로 옮깁니다
        /// (GPU 안 복사, spec-09b RT3b 기하 풀). dst 는 고정·정적(동적 아님) 저장 버퍼이고 dstOffset 은 4 의 배수입니다. 앞선 쓰기(메시 업로드·
        /// 앞 디스패치)를 복사가 보고, 복사 결과를 뒤 디스패치·빌드·뒤 노드의 셰이더 읽기가 봅니다(memoryBarrier 없이). 갱신 가능 메시·범위 밖은
        /// 알리고 건너뜁니다. 지금은 RAY_QUERY 백엔드(Vulkan·D3D12)만 하고 나머지는 알리고 건너뜁니다(후반 RT3e 컴퓨트 BVH 가 넓힘).
        void copyMesh(const Mesh& mesh, const StorageBuffer& dst, uint64_t dstOffset = 0);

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
        /// 저장 텍스처의 (층 layer, 밉 mip) 하나(spec-04r G10b). 2D 배열은 layer 가 층, 3D 는 layer 가 그 밉의 z 조각, 2D 는 0. 받는 쪽은 그 밉으로
        /// 만든 것(createCopyTarget(…, mip))이어야 하고, 사각형은 그 밉 안이어야 합니다(아니면 알리고 건너뜀).
        void copy(const Texture& texture, const CopyTarget& target, uint32_t x = 0, uint32_t y = 0, uint32_t layer = 0, uint32_t mip = 0);
        /// 텍스처의 밉 1 ~ 끝을 밉 0 에서 다시 채웁니다(spec-38 GB②, TextureCreationOptions::generateMips 로 만든 것만 — 아니면 알리고 건너뜀).
        /// 층 [firstLayer, firstLayer + layerCount) 만(큐브는 면, 2D 는 0 하나). layerCount 가 끝을 넘으면 끝까지 줄입니다.
        /// GLES·WebGL 은 층을 고르지 못해 늘 모든 층을 채웁니다(다른 층도 제 밉 0 에서 다시 만들어짐 — 밉 1 이상에 따로 그린 내용은 덮임).
        /// 앞선 노드의 쓰기(밉 0 에 그리기·저장)를 보려면 그 노드를 선행으로 거십시오. 끝나면 모든 밉이 다른 노드에서 샘플링할 수 있는 상태입니다.
        void generateMips(const Texture& texture, uint32_t firstLayer = 0, uint32_t layerCount = UINT32_MAX);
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
