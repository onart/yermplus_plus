#ifndef YR_GFX_D3D12_H_
#define YR_GFX_D3D12_H_

// 저수준 접근(D3D12): 엔진이 쓰고 있는 D3D12 객체를 꺼내 주어, 엔진의 길과 함께 원시 D3D12 명령을 이어 쓰게 합니다.
// 엔진은 이 헤더를 include 하지 않습니다. 쓰는 쪽이 백엔드에 맞는 저수준 헤더를 골라 include 합니다(정의는 yr_gfx_d3d12.cpp).
//
// 소유: 꺼낸 것은 전부 엔진 소유이고 AddRef 하지 않은 빌린 포인터입니다. Release 하지 않습니다. 엔진 핸들이 살아 있는 동안만 유효하고,
//       디바이스를 다시 만들면(어댑터 바꾸기·free) 이전에 꺼낸 값은 모두 무효입니다.
// 지금 사본: 링 사본이 있는 버퍼(갱신 가능 Mesh·UniformBuffer·StorageBuffer)는 지금 사본을, 세트는 지금 묶일 변형(사본 조합)을 줍니다.
//       update 로 사본이 바뀌면 다시 꺼냅니다.
// 상태: 엔진은 기록 중 묶은 루트 서명·PSO·세트(루트 인자)·정점 버퍼를 기억해 같은 것을 다시 묶지 않습니다. 원시 명령으로 그 상태를 바꿨으면
//       엔진 원시 함수(bindPipeline·draw 등)를 다시 부르기 전에 forgetState(pass) 를 부릅니다. 부르지 않으면 결과는 정해지지 않습니다.
//       디스크립터 힙: 엔진은 명령 목록을 열 때 getCbvSrvUavHeap()·getSamplerHeap() 둘을 한 번 묶고 다시 묶지 않습니다. 원시로
//       SetDescriptorHeaps 를 불렀으면 forgetState(pass) 가 엔진 힙을 다시 묶습니다.
//       뷰포트·가위·push(루트 상수)는 엔진이 기억하지 않으므로 잊기와 상관없지만, 바꿨으면 엔진 그리기 전에 다시 정합니다.
// 리소스 상태: 엔진 리소스를 원시 배리어로 다른 상태로 옮겼으면 같은 기록 안에서 받았을 때의 상태(getState)로 돌려놓습니다.
//       렌더 패스(BeginRenderPass) 안에서는 타깃 상태를 바꿀 수 없으니 컴퓨트 노드(ComputeRecorder::record)에서 합니다.
//       데이터로 만든 텍스처와 고정 버퍼는 늘 COMMON 이고 읽을 때 암묵 승격, 명령 목록 끝에서 쇠퇴합니다. 갱신 가능 사본은 UPLOAD 힙(GENERIC_READ)입니다.
// 수명: 원시 명령에 쓴 엔진 리소스는 엔진이 사용 번호를 모릅니다. 그 기록이 든 제출이 끝날 때까지(lastCompleted 로 확인) 핸들을 놓지 않습니다.
//       사용자가 엔진 디바이스로 만든 객체도 같은 번호로 놓을 때를 정합니다.
// 유효 범위·스레드:
//   - 그래픽스 쪽(인자 없는 함수)은 tick 스레드에서만 부릅니다. 디바이스가 없으면 nullptr·0 입니다. 힙 둘은 기록 콜백에서도 됩니다.
//   - 명령 목록과 화면 패스의 지금 백버퍼·RTV 는 그 패스를 든 노드가 record 를 부르는 동안에만 유효합니다. 밖에서 부르면 알리고 nullptr 입니다.
//     병렬 기록 노드는 자기 스레드의 명령 목록을 받습니다.
//   - 그 밖의 패스 쪽(타깃 리소스·RTV·DSV·상태)과 리소스 쪽은 핸들이 살아 있으면 언제든 됩니다(tick 또는 그 노드의 기록 콜백).
//     병렬 기록 콜백 안에서는 yr_gfx_resource.h 머리의 스레드 절처럼 읽기만 하고, 원시 명령으로 리소스 내용을 바꾸는 것은 사용자 책임입니다.
// 실패: 빈 핸들·지난 디바이스의 핸들·범위 밖 번호는 알리고(YR_DEBUG_ALERT) nullptr(디스크립터 핸들은 ptr 0, 상태는 COMMON, 루트 인자 번호는 -1)입니다.

#include "../../core/yr_gfx.h"
#include "../../core/yr_gfx_pass.h"

#if defined(_WIN32)
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#endif
#include <d3d12.h>
#include <dxgi1_6.h>
#if defined(_MSC_VER) && !defined(__clang__)
#   pragma warning(push, 0)
#elif defined(__clang__)
#   pragma clang diagnostic push
#   pragma clang diagnostic ignored "-Weverything"
#endif
#include "../../../externals/d3d12ma/D3D12MemAlloc.h"
#if defined(_MSC_VER) && !defined(__clang__)
#   pragma warning(pop)
#elif defined(__clang__)
#   pragma clang diagnostic pop
#endif

namespace yr {

    class GfxLowLevel {
    public:
        GfxLowLevel() = delete;
        ~GfxLowLevel() = delete;

        /// 세트 하나가 루트 서명에서 차지하는 루트 인자 번호. 없으면 -1.
        struct RootParameters {
            /// 정적 UBO(CBV) + 텍스처(SRV) + 정적 저장 버퍼(SRV·UAV) + 저장 텍스처(SRV·UAV) 디스크립터 테이블. getDescriptorTable(set) 을 넣습니다.
            int32_t table = -1;
            /// 샘플러 테이블. 엔진은 그리기마다 세트의 샘플러를 샘플러 링에 복사해 넣으므로 세트에 고정된 테이블이 없습니다
            /// (원시로 묶으려면 getSamplerDescriptor 를 사용자 힙에 복사).
            int32_t samplerTable = -1;
            /// 동적 UBO 칸마다 루트 CBV 하나씩 이어짐(주소 = 버퍼 지금 사본 + 칸 번호 × 칸 간격 256).
            int32_t firstDynamic = -1;
            /// 동적 저장 버퍼 칸마다 루트 SRV(readonly)·UAV 하나씩 이어짐.
            int32_t firstDynamicStorage = -1;
        };

        // ---- 그래픽스 쪽(tick) ---------------------------------------------------------------------
        static IDXGIFactory4* getFactory();
        /// 엔진은 어댑터 객체를 들고 있지 않아 LUID 를 줍니다(IDXGIFactory4::EnumAdapterByLuid 로 얻음). 디바이스가 없으면 0.
        static LUID getAdapterLuid();
        static ID3D12Device* getDevice();
        static D3D12MA::Allocator* getAllocator();
        /// 직접(그래픽스) 큐와 그 펜스. 노드의 그리기·컴퓨트·present 가 여기 내고, 펜스 값이 제출 번호입니다. 엔진 밖에서 내면 노드의
        /// 제출 순서와 번호를 거치지 않으니, 내야 하면 그래프 실행 밖(tick)에서 내고 자기 펜스로 기다립니다. 엔진 펜스에 Signal 하지 않습니다.
        static ID3D12CommandQueue* getDirectQueue();
        static ID3D12Fence* getFence();
        /// 그래픽스 큐에 마지막으로 낸 제출 번호(펜스에 건 값)와 GPU 가 끝낸 번호. 둘 다 단조 증가합니다.
        /// 기록 콜백 안에서 지금 기록이 들 제출의 번호는 lastSubmitted() 보다 큽니다(아직 내지 않음).
        static uint64_t lastSubmitted();
        static uint64_t lastCompleted();
        /// 엔진이 명령 목록마다 묶는 셰이더에 보이는 힙: CBV/SRV/UAV(세트의 테이블이 여기 있음)와 샘플러 링. 디바이스 수명 동안 같습니다.
        static ID3D12DescriptorHeap* getCbvSrvUavHeap();
        static ID3D12DescriptorHeap* getSamplerHeap();
        /// 그래픽스 쪽 잊기. D3D12 는 묶기 기억이 명령 목록(패스)마다라 아무것도 하지 않습니다(힙도 패스 쪽 잊기가 다시 묶음).
        static void forgetState();

        // ---- 패스 쪽 ----------------------------------------------------------------------------------
        /// 지금 기록 중인 명령 목록(record 안에서만). BeginRenderPass 안입니다.
        static ID3D12GraphicsCommandList4* getCommandList(const RenderPass& pass);
        /// 컴퓨트 노드의 명령 목록(record 안에서만). 렌더 패스 밖입니다.
        static ID3D12GraphicsCommandList4* getCommandList(const ComputePass& pass);
        /// 색 타깃 i 의 리소스와 RTV(셰이더에 안 보이는 힙). 화면 패스의 0 은 지금 백버퍼라 record 안에서만 됩니다.
        static ID3D12Resource* getColorResource(const RenderPass& pass, uint32_t i);
        static D3D12_CPU_DESCRIPTOR_HANDLE getRtv(const RenderPass& pass, uint32_t i);
        static ID3D12Resource* getDepthResource(const RenderPass& pass);
        static D3D12_CPU_DESCRIPTOR_HANDLE getDsv(const RenderPass& pass);
        /// 색 타깃 i·깊이 타깃의 지금 상태. record 안에서는 RENDER_TARGET·DEPTH_WRITE 이고, 노드 사이는 sampledAfter 면 셰이더 읽기
        /// (NON_PIXEL | PIXEL_SHADER_RESOURCE), 아니면 그리기 상태입니다. 화면 패스의 0 은 record 안에서만 됩니다.
        /// 텍스처 타깃(spec-38 GB①)은 그 하위 자원 하나의 상태이고, 노드 사이는 텍스처의 노드 사이 상태(getState(texture))입니다.
        static D3D12_RESOURCE_STATES getState(const RenderPass& pass, uint32_t i);
        static D3D12_RESOURCE_STATES getDepthState(const RenderPass& pass);
        /// 패스 쪽 잊기(record 안에서만): 이 패스가 명령 목록에 묶었다고 기억하는 루트 서명·PSO·세트·정점·인덱스 버퍼를 모름으로 돌리고,
        /// 엔진의 디스크립터 힙 둘을 다시 묶습니다. bindSet 으로 정해 둔 세트는 남습니다(다음 그리기 직전에 다시 묶음).
        /// 파이프라인은 다시 bindPipeline 해야 그릴 수 있습니다.
        static void forgetState(RenderPass& pass);
        static void forgetState(ComputePass& pass);

        // ---- 리소스 ----------------------------------------------------------------------------------
        /// 버퍼 리소스(지금 사본)와 그 D3D12MA 할당. 메시는 정점 영역 뒤에 인덱스 영역이 같은 버퍼에 있습니다(getIndexOffset).
        static ID3D12Resource* getResource(const Mesh& mesh);
        static ID3D12Resource* getResource(const UniformBuffer& buffer);
        static ID3D12Resource* getResource(const StorageBuffer& buffer);
        static D3D12MA::Allocation* getAllocation(const Mesh& mesh);
        static D3D12MA::Allocation* getAllocation(const UniformBuffer& buffer);
        static D3D12MA::Allocation* getAllocation(const StorageBuffer& buffer);
        /// 메시 버퍼 안 인덱스 영역의 시작 바이트. 인덱스가 없으면 0.
        static uint64_t getIndexOffset(const Mesh& mesh);
        static ID3D12Resource* getResource(const Texture& texture);
        static D3D12MA::Allocation* getAllocation(const Texture& texture);
        /// 텍스처의 SRV·UAV 원본(셰이더에 안 보이는 힙 — CopyDescriptors 로 셰이더에 보이는 힙에 복사해 씀). 없으면 ptr 0
        /// (SRV 는 sampledAfter 가 아닌 타깃, UAV 는 저장 텍스처가 아닌 것).
        static D3D12_CPU_DESCRIPTOR_HANDLE getSrvDescriptor(const Texture& texture);
        static D3D12_CPU_DESCRIPTOR_HANDLE getUavDescriptor(const Texture& texture);
        /// 텍스처의 노드 사이 상태. 데이터로 만든 텍스처와 저장 텍스처는 COMMON 입니다. renderTarget 텍스처(spec-38 GB①)는 색이면 COMMON,
        /// 깊이면 셰이더 읽기(NON_PIXEL | PIXEL_SHADER_RESOURCE — 깊이 리소스는 암묵 승격이 없음)이고, 모든 하위 자원이 그 상태입니다.
        /// 패스 타깃(colorTarget·depthTarget 으로 꺼낸 것)은 패스가 상태를 따라가므로 알리고 COMMON — getState(pass, i) 를 씁니다.
        static D3D12_RESOURCE_STATES getState(const Texture& texture);
        /// 컴퓨트 노드 안의 지금 상태(record 안에서만). 저장 리소스는 그 노드가 디스패치 때 UAV·셰이더 읽기로 옮기고 노드 끝에 COMMON 으로
        /// 돌리므로, 옮긴 뒤면 그 상태이고 아니면 COMMON 입니다.
        static D3D12_RESOURCE_STATES getState(const ComputePass& pass, const Texture& texture);
        static D3D12_RESOURCE_STATES getState(const ComputePass& pass, const StorageBuffer& buffer);
        /// 샘플러 원본(셰이더에 안 보이는 힙).
        static D3D12_CPU_DESCRIPTOR_HANDLE getSamplerDescriptor(const Sampler& sampler);
        static ID3D12PipelineState* getPipelineState(const Pipeline& pipeline);
        static ID3D12RootSignature* getRootSignature(const Pipeline& pipeline);
        static ID3D12PipelineState* getPipelineState(const ComputePipeline& pipeline);
        static ID3D12RootSignature* getRootSignature(const ComputePipeline& pipeline);
        /// 세트 자리 set 의 루트 인자 번호. 선언하지 않은 자리는 모두 -1.
        static RootParameters getRootParameters(const Pipeline& pipeline, uint32_t set);
        static RootParameters getRootParameters(const ComputePipeline& pipeline, uint32_t set);
        /// push 의 루트 상수 인자 번호(SetGraphicsRoot32BitConstants·SetComputeRoot32BitConstants). push 가 없으면 -1.
        static int32_t getPushParameter(const Pipeline& pipeline);
        static int32_t getPushParameter(const ComputePipeline& pipeline);
        /// 지금 묶일 변형의 CBV/SRV/UAV 테이블 시작(getCbvSrvUavHeap() 안의 GPU 핸들). 그 변형이 아직 없으면 만듭니다. 테이블이 빈 세트면 ptr 0.
        static D3D12_GPU_DESCRIPTOR_HANDLE getDescriptorTable(const ShaderResourceSet& set);
    };
}

#endif
