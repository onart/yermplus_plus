#ifndef YR_GFX_D3D11_H_
#define YR_GFX_D3D11_H_

// 저수준 접근(D3D11): 엔진이 쓰고 있는 D3D11 객체를 꺼내 주어, 엔진의 길과 함께 원시 D3D11 호출을 이어 쓰게 합니다.
// 엔진은 이 헤더를 include 하지 않습니다. 쓰는 쪽이 백엔드에 맞는 저수준 헤더를 골라 include 합니다(정의는 yr_gfx_d3d11.cpp).
//
// 소유: 꺼낸 것은 전부 엔진 소유이고 AddRef 하지 않은 빌린 포인터입니다. Release 하지 않습니다. 엔진 핸들이 살아 있는 동안만 유효하고,
//       디바이스를 다시 만들면(어댑터 바꾸기·free) 이전에 꺼낸 값은 모두 무효입니다.
// 즉시형: 명령 버퍼가 없고, 원시 호출은 즉시 컨텍스트(getContext)에 바로 들어갑니다. 패스의 기록 콜백 안이든 그래프 밖(tick)이든
//       같은 컨텍스트입니다. 엔진은 완료를 추적하지 않으므로(놓는 즉시 Release — 드라이버가 미룸) 제출·완료 번호를 묻는 함수가 없습니다.
// 상태: 엔진은 두 곳에 묶기 기억을 둡니다. 원시 호출로 그 상태를 바꿨으면 엔진 원시 함수를 다시 부르기 전에 잊기를 부릅니다.
//       부르지 않으면 결과는 정해지지 않습니다.
//   - 패스 쪽 forgetState(pass): 패스가 묶은 파이프라인(셰이더·입력 레이아웃·상태 객체·토폴로지)·정점·인덱스 버퍼. 패스의 타깃
//     (OMSetRenderTargets)도 다시 묶습니다 — 엔진은 패스를 열 때 한 번만 묶습니다.
//   - 그래픽스 쪽 forgetState(): 컨텍스트 전체에 걸친 정점·픽셀 단계의 상수 버퍼(push 의 b0 포함)·SRV·샘플러 묶음. 다음 패스를 열 때
//     정점·픽셀 단계의 SRV 칸을 모두 풉니다.
//   뷰포트·가위는 엔진이 기억하지 않으므로(늘 다시 넣음) 잊기와 상관없지만, 바꿨으면 엔진 그리기 전에 다시 정합니다.
//   컴퓨트 단계의 묶음은 엔진이 디스패치마다 다시 넣고, 컴퓨트 노드 끝에 풉니다.
// 유효 범위·스레드: 모든 함수는 tick 스레드에서 부릅니다(D3D11 은 병렬 기록이 없어 기록 콜백도 tick). 패스 쪽 잊기는 record 안에서만이고,
//       밖에서 부르면 알리고 무시합니다.
// 실패: 빈 핸들·지난 디바이스의 핸들·범위 밖 번호는 알리고(YR_DEBUG_ALERT) nullptr(레지스터는 SHADER_NO_REGISTER)입니다.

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
#include <d3d11_1.h>

namespace yr {

    class GfxLowLevel {
    public:
        GfxLowLevel() = delete;
        ~GfxLowLevel() = delete;

        // ---- 그래픽스 쪽 ----------------------------------------------------------------------------
        static ID3D11Device* getDevice();
        static ID3D11DeviceContext* getContext();
        /// 11.1 런타임이면 그 컨텍스트(DiscardView·*SetConstantBuffers1). 아니면(YR_D3D11_FORCE_11_0 포함) nullptr.
        static ID3D11DeviceContext1* getContext1();
        /// 그래픽스 쪽 잊기(위 머리 주석).
        static void forgetState();

        // ---- 패스 쪽 ----------------------------------------------------------------------------------
        /// 색 타깃 i 의 텍스처와 RTV. 화면 패스의 0 은 RTV 만 있고(백버퍼 텍스처는 엔진이 들지 않음 — 텍스처는 알리고 nullptr),
        /// 그 RTV 는 record 안에서만 지금 백버퍼의 것입니다.
        static ID3D11Texture2D* getColorTexture(const RenderPass& pass, uint32_t i);
        static ID3D11RenderTargetView* getRtv(const RenderPass& pass, uint32_t i);
        static ID3D11Texture2D* getDepthTexture(const RenderPass& pass);
        static ID3D11DepthStencilView* getDsv(const RenderPass& pass);
        /// 패스 쪽 잊기(record 안에서만, 위 머리 주석). bindSet 으로 정해 둔 세트는 남습니다. 파이프라인은 다시 bindPipeline 해야 그릴 수 있습니다.
        static void forgetState(RenderPass& pass);
        /// 컴퓨트 노드 쪽 잊기(record 안에서만): 묶은 컴퓨트 셰이더 기억을 모름으로 돌립니다.
        static void forgetState(ComputePass& pass);

        // ---- 리소스 ----------------------------------------------------------------------------------
        /// 버퍼. 메시는 정점 영역 뒤에 인덱스 영역이 같은 버퍼에 있습니다(getIndexOffset). 갱신 가능 버퍼도 버퍼는 하나입니다(DYNAMIC + WRITE_DISCARD).
        /// 동적 UBO 의 칸 위치는 그리기 때 정해집니다(11.1 은 링의 이어 쓴 자리, 11.0 은 고른 칸을 단일 CB 로 옮김) — 원시로 묶으려면
        /// 정적 UBO 를 쓰거나 사용자 버퍼를 둡니다.
        static ID3D11Buffer* getBuffer(const Mesh& mesh);
        static ID3D11Buffer* getBuffer(const UniformBuffer& buffer);
        static ID3D11Buffer* getBuffer(const StorageBuffer& buffer);
        /// 메시 버퍼 안 인덱스 영역의 시작 바이트. 인덱스가 없으면 0.
        static uint32_t getIndexOffset(const Mesh& mesh);
        /// 정적 저장 버퍼 전체의 원시(R32_TYPELESS, RAW) 뷰. 동적 저장 버퍼는 칸마다 뷰를 쓸 때 만들어 nullptr. UAV 는 쓰는 버퍼만.
        static ID3D11ShaderResourceView* getSrv(const StorageBuffer& buffer);
        static ID3D11UnorderedAccessView* getUav(const StorageBuffer& buffer);
        static ID3D11Texture2D* getTexture(const Texture& texture);
        /// 텍스처의 SRV(sampledAfter 가 아닌 타깃은 없음)와 UAV(저장 텍스처만). 없으면 nullptr.
        static ID3D11ShaderResourceView* getSrv(const Texture& texture);
        static ID3D11UnorderedAccessView* getUav(const Texture& texture);
        static ID3D11SamplerState* getSamplerState(const Sampler& sampler);
        static ID3D11VertexShader* getVertexShader(const Pipeline& pipeline);
        /// 깊이만 그리는 파이프라인이면 nullptr.
        static ID3D11PixelShader* getPixelShader(const Pipeline& pipeline);
        /// 정점·인스턴스 흐름이 없으면 nullptr.
        static ID3D11InputLayout* getInputLayout(const Pipeline& pipeline);
        static ID3D11RasterizerState* getRasterizerState(const Pipeline& pipeline);
        static ID3D11DepthStencilState* getDepthStencilState(const Pipeline& pipeline);
        static ID3D11BlendState* getBlendState(const Pipeline& pipeline);
        static ID3D11ComputeShader* getComputeShader(const ComputePipeline& pipeline);
        /// 파이프라인 단계 stage(0 정점, 1 픽셀)에서 세트 set 의 type 자리가 쓰는 레지스터 시작(b·t·s·u 는 타입이 정함, 읽기 전용 저장 버퍼는 t).
        /// 그 단계가 선언하지 않았으면 SHADER_NO_REGISTER. push 는 늘 b(SHADER_D3D11_PUSH_REGISTER) 입니다.
        static uint8_t getRegister(const Pipeline& pipeline, uint32_t stage, uint32_t set, ShaderResourceType type);
    };
}

#endif
