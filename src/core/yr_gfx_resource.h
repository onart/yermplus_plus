#ifndef YR_GFX_RESOURCE_H_
#define YR_GFX_RESOURCE_H_

// 그래픽스 리소스의 공용 앞면. 생성 함수는 Graphics(yr_gfx.h)의 정적 함수이고, 정의는 링크된 백엔드의
// 번역 단위가 합니다(빌드당 백엔드 하나, 가상 디스패치 없음). 백엔드와 무관한 공용 부분은 yr_gfx_resource.cpp 입니다.
//
// 소유: 핸들은 엔진 소유자 타입(Shared)입니다. 복사하면 참조가 늘고, 마지막 참조가 놓이면 백엔드의 지연 해제
//       목록으로 가서 그 리소스를 쓴 제출이 끝난 뒤(펜스로 관찰한 완료) 실제로 해제됩니다. 프레임 수로 추정하지
//       않습니다. 리소스를 묶은 쪽(세트)은 참조를 쥡니다. 파이프라인은 셰이더 모듈을 쥐지 않습니다(만든 뒤 모듈을 놓아도 됩니다).
// 업로드: 처음 데이터는 스테이징을 거쳐 전송 명령으로 올리고 CPU 는 기다리지 않습니다. 그 리소스를 쓰는 제출 직전에
//       아직 덜 끝났으면 그때 CPU 가 기다립니다(멈칫을 피하려면 isUploaded 로 확인). 생성마다 바로 제출하고,
//       묶음(UploadBatch) 안에서 만든 것은 묶음이 끝날 때 한 번에 제출합니다.
// 스레드: 생성 함수, 핸들의 복사·해제, 공개 멤버 함수는 모두 tick 스레드에서만 부릅니다. 카운터는 원자적이 아닙니다.
//       예외는 병렬 기록 노드(GfxGraph::setParallel)의 기록 콜백 하나입니다. 그 안에서는 그 패스의 원시 함수·record(DrawItem)·push 와
//       이미 만든 리소스의 읽기(크기 질의 등)만 됩니다. 생성, 핸들 복사·해제, update, 업로드 묶음, 그래프 고치기, 다른 노드의 원시 함수는
//       안 되고, 디버그 빌드는 알린 뒤 무시합니다. 갱신은 그래프 실행 전에 tick 에서 합니다. 기록 중 알림은 tick 의 lastResult 를 바꾸지 않습니다.
// 오류: 생성이 실패하면 빈 핸들을 돌려줍니다. 이유는 Graphics::lastResult()(공용), Graphics::lastReason()(UNSUPPORTED·
//       MISMATCH 의 구체적 원인, GfxReason)과 Graphics::backendResult()(백엔드 고유 값: VkResult, HRESULT, GLenum 등)로 묻습니다.
// 준고급: 일부 백엔드에만 있는 기능은 Graphics::supports(GfxFeature)로 먼저 묻고, 쓰면 미지원 백엔드에서는
//       GfxResult::UNSUPPORTED 로 실패합니다. 그 기능의 인터페이스는 여기 기본 옵션과 따로 둡니다.
//
// 규약(yr_projection.h 와 같음): 왼손, NDC y 위, 역 Z 라 깊이는 0 으로 지우고 비교 기본은 GREATER 입니다.
// 앞면은 화면에서 시계 방향으로 감긴 삼각형이고, 모든 백엔드가 이 감김을 그대로 넣습니다. Vulkan 도 뒤집지 않습니다 —
// 호스트 투영의 y 뒤집기(Y_FLIPPED)가 클립 공간의 감김을 거꾸로 만들지만, Vulkan 은 감김을 y 가 아래인 프레임버퍼 좌표에서
// 판정하므로 두 뒤집기가 상쇄되어 상과 감김이 함께 바로 섭니다(2026-10-18 실측: 행렬 투영 뒤 화면상 시계 방향 삼각형이
// VK_FRONT_FACE_CLOCKWISE 에서 앞면).

#include <cstddef>
#include <cstdint>

#include "yr_shared.h"
#include "yr_string.h"   // StringView(핸들의 setDebugName)
#include "yr_gpu_capture_abi.h"   // 빌드 스위치 YR_GPU_CAPTURE
#include "../shaders/yr_shader_format.h"

// GPU 측정·디버그 이름 빌드 스위치(spec-29 GT): CMake YERM_GPU_PROFILE(AUTO = Debug 켬·Release 끔 | ON | OFF) → YR_GPU_PROFILE 1·0.
// AUTO 는 정의를 넣지 않고 여기서 NDEBUG 로 고릅니다(yr_debug_param.h 와 같은 꼴). 끄면 노드 이름·자원 이름·구간·측정 고리가 모두
// noop(yr_gpu_profile.h).
#ifndef YR_GPU_PROFILE
#   ifdef NDEBUG
#       define YR_GPU_PROFILE 0
#   else
#       define YR_GPU_PROFILE 1
#   endif
#endif

// 디버그 이름을 저장하는가: 측정(노드 묶기·원래 핸들 이름)과 캡처(spec-65 FC — 명령 목록의 이름) 가운데 하나라도 켜졌으면.
// 원래 핸들에 이름을 다는 것은 측정 스위치만 봅니다.
#define YR_GPU_DEBUG_NAMES (YR_GPU_PROFILE || YR_GPU_CAPTURE)

namespace yr {

    class Graphics;
    /// 저수준 접근: 엔진이 쓰는 백엔드 객체를 꺼내 줍니다. 정의는 백엔드마다 src/gfx/<backend>/yr_gfx_<backend>.h
    /// (GLES·WebGL 은 gles_common/yr_gfx_gles_lowlevel.h)이고, 쓰는 쪽이 골라 include 합니다. 공개 클래스들의 friend 입니다.
    class GfxLowLevel;
    class RenderPassChain;   // yr_gfx_pass.h
    class AccelerationStructure;   // 아래 가속 구조 절

    // =====================================================================
    // 결과·기능
    // =====================================================================

    /// 그래픽스 함수의 공용 결과. 백엔드 고유 값은 Graphics::backendResult() 로 따로 봅니다.
    enum class GfxResult : uint32_t {
        OK,
        /// 이 백엔드·장치에 없는 기능이나 포맷.
        UNSUPPORTED,
        /// 옵션 값이 범위 밖이거나 서로 맞지 않음(필수 값 없음, 크기 0 등).
        INVALID_ARGUMENT,
        /// 셰이더 반영과 옵션이 어긋남(정점 사양, 세트 레이아웃, 리소스 개수·타입).
        MISMATCH,
        /// 셰이더 컨테이너를 읽을 수 없음(형식 버전·타입 순서 해시가 다름, 손상). 다시 구우십시오.
        BAD_SHADER,
        /// 셰이더 컨테이너에 이 백엔드의 블롭이 없음(그 대상으로 굽지 않았거나 쓰는 기능으로 못 감).
        NO_SHADER_BLOB,
        OUT_OF_HOST_MEMORY,
        OUT_OF_DEVICE_MEMORY,
        /// 디바이스가 없음(Graphics::init 전·free 뒤) 또는 소실됨.
        DEVICE_LOST,
        /// 위로 분류하지 못한 백엔드 실패. backendResult() 를 보십시오.
        BACKEND_ERROR,
    };

    /// 실패의 구체적 원인. Graphics::lastReason() 으로 묻습니다. 결과가 UNSUPPORTED·MISMATCH 일 때 채우고(값마다 어느 결과와
    /// 짝인지 적음 — INVALID_ARGUMENT·NO_SHADER_BLOB 에도 짝이 적힌 값이 있음: SHARED_TARGET·BLOB_STRIPPED), 그 밖에는 NONE 입니다. 프로그램이 원인으로 갈라 대체 경로를 고를 수 있게 하려는 것입니다. 새 값은 맨 뒤에.
    enum class GfxReason : uint32_t {
        NONE,
        /// UNSUPPORTED: 링크된 백엔드가 이 기능을 아직 구현하지 않음.
        NOT_IMPLEMENTED,
        /// UNSUPPORTED: 장치가 이 포맷을 셰이더에서 샘플링하지 못함(Graphics::supportsFormat(f, SAMPLED)).
        FORMAT_SAMPLED,
        /// UNSUPPORTED: 장치가 이 포맷을 색 타깃으로 쓰지 못함.
        FORMAT_COLOR_TARGET,
        /// UNSUPPORTED: 장치가 이 포맷을 깊이·스텐실 타깃으로 쓰지 못함.
        FORMAT_DEPTH_TARGET,
        /// UNSUPPORTED: 깊이 포맷 텍스처를 데이터로 만듦(깊이 텍스처는 렌더 타깃에서 생김).
        DEPTH_TEXTURE,
        /// UNSUPPORTED: 텍스처의 너비·높이(배열이면 층 수도)가 장치 한도를 넘음.
        TEXTURE_SIZE,
        /// UNSUPPORTED: 렌더 타깃(패스)의 너비·높이가 장치 한도를 넘음.
        TARGET_SIZE,
        /// UNSUPPORTED: 유니폼 버퍼 칸 크기가 장치 한도를 넘음.
        UNIFORM_BUFFER_SIZE,
        /// UNSUPPORTED: 장치에 그 셰이더 단계(지오메트리·테셀레이션 등)가 없음.
        SHADER_STAGE,
        /// UNSUPPORTED: 파이프라인이 쓰는 세트 리소스 수나 push 크기가 장치 한도를 넘음.
        RESOURCE_LIMIT,
        /// UNSUPPORTED: 세트에 채울 수 없는 리소스 타입(결합 샘플러·입력 첨부, 장치에 없는 저장 버퍼·저장 텍스처)이 있음.
        RESOURCE_TYPE,
        /// UNSUPPORTED: 세트 하나에 갱신 가능 UBO 가 백엔드 한도(Vulkan 32)보다 많음.
        UPDATABLE_BUFFER_COUNT,
        /// MISMATCH: 파이프라인의 TargetLayout 이 사슬 서브패스와 맞지 않음(모르는 사슬 배치, 번호가 사슬 밖, 색·깊이 포맷이 그 서브패스와
        /// 다름, 깊이를 읽기 전용으로 쓰는 서브패스에 깊이 쓰기). 사슬 없이 번호만 0 이 아니어도 이것입니다.
        SUBPASS,
        /// UNSUPPORTED: 장치(백엔드)가 그 표본 수를 어느 타깃 포맷으로도 못 함(WebGPU 의 2·8, 장치 한도 밖 등 — spec-04q G9a).
        /// 포맷 하나만 안 되면 FORMAT_MULTISAMPLE 입니다.
        MULTISAMPLE,
        /// UNSUPPORTED: 정점 간격이나 속성 수가 장치 한도를 넘음.
        VERTEX_INPUT_LIMIT,
        /// UNSUPPORTED: 정점 속성의 타입·성분 수·정규화 조합이 없음(8·16비트 3성분, 정규화 32비트 정수 등).
        VERTEX_FORMAT,
        /// UNSUPPORTED: 점 그리기(준고급 POINT_LIST).
        POINT_LIST,
        /// UNSUPPORTED: 색 타깃마다 블렌드나 색 쓰기 마스크가 다른데 장치가 독립 블렌드를 못 함.
        INDEPENDENT_BLEND,
        /// UNSUPPORTED: SRC1 블렌드 인자(이중 소스)를 장치가 못 하거나 색 타깃이 장치 한도보다 많음.
        DUAL_SOURCE_BLEND,
        /// UNSUPPORTED: 스텐실 앞·뒷면의 reference·writeMask·compareMask 가 다름(D3D11 등은 면마다 따로 두지 못함).
        STENCIL_FACES_DIFFER,
        /// UNSUPPORTED: 색 블렌드 인자에 CONSTANT_ALPHA·ONE_MINUS_CONSTANT_ALPHA(D3D11 등은 상수 색만 있음. 알파 인자 자리는 됨).
        CONSTANT_ALPHA_COLOR_FACTOR,
        /// MISMATCH: 정점 셰이더가 읽는 location 에 정점 속성이 없음.
        VERTEX_INPUT_MISSING,
        /// MISMATCH: 정점 속성의 성분 수가 셰이더 입력이 읽는 수보다 적음(많은 것은 됨 — 남는 성분은 버려짐).
        VERTEX_INPUT_COMPONENTS,
        /// MISMATCH: 정점 속성의 타입·정규화가 셰이더 입력의 기본 타입(float·int·uint)과 맞지 않음.
        VERTEX_INPUT_TYPE,
        /// MISMATCH: 한 세트를 정점·프래그먼트 단계가 다르게 선언함.
        STAGE_SET_LAYOUT,
        /// MISMATCH: 세트에 준 리소스 개수가 레이아웃의 타입별 개수와 다름.
        SET_RESOURCE_COUNT,
        /// MISMATCH: 정적 UBO 자리에 dynamic = true 버퍼를, 또는 동적 자리에 dynamic = false 버퍼를 줌.
        UBO_DYNAMIC_FLAG,
        /// MISMATCH: 한 텍스처를 정점·프래그먼트 단계가 서로 다른 샘플러와 짝지음(GL 은 텍스처 유닛 하나에 샘플러 하나뿐).
        TEXTURE_SAMPLER_PAIR,
        /// UNSUPPORTED: 장치가 이 포맷을 저장 텍스처로 쓰지 못함(Graphics::supportsFormat(f, STORAGE·STORAGE_READ_WRITE)).
        FORMAT_STORAGE,
        /// UNSUPPORTED: 저장 텍스처가 2D·2D 배열·3D 가 아님(큐브는 없음), 또는 3D 인데 장치가 저장 3D 를 못 함
        /// (GfxFeature::STORAGE_TEXTURE_3D 거짓, spec-09b RT3a).
        /// MISMATCH(세트): 저장 텍스처 자리의 텍스처 타입이 셰이더 선언과 다름 — image2DArray 자리에 배열이 아닌 텍스처, image2D 자리에
        /// 배열 텍스처(spec-04r G10, 레이아웃의 ShaderSetLayout::storageArray).
        STORAGE_TEXTURE_TYPE,
        /// UNSUPPORTED: 셰이더가 쓰는(writable) 저장 버퍼를 갱신 가능(fixed = false)으로 만듦(아직 없음).
        WRITABLE_UPDATE,
        /// UNSUPPORTED: 저장 버퍼 칸 크기가 장치 한도를 넘음.
        STORAGE_BUFFER_SIZE,
        /// UNSUPPORTED: 그래픽스 파이프라인(정점·조각 셰이더)이 저장 리소스에 씀(readonly 가 아닌 저장 버퍼·저장 텍스처). 컴퓨트만 씁니다.
        GRAPHICS_STORAGE_WRITE,
        /// MISMATCH: 정적 저장 버퍼 자리에 dynamic = true 버퍼를, 또는 동적 자리에 dynamic = false 버퍼를 줌.
        STORAGE_DYNAMIC_FLAG,
        /// MISMATCH: 셰이더가 쓰는 저장 버퍼 자리에 writable = false 버퍼를 줌.
        STORAGE_WRITABLE_FLAG,
        /// MISMATCH: 저장 텍스처 자리에 storage = false 텍스처를 줌.
        STORAGE_TEXTURE_FLAG,
        /// MISMATCH: 저장 텍스처의 포맷이 셰이더의 포맷 한정자와 다름.
        STORAGE_TEXTURE_FORMAT,
        /// UNSUPPORTED: 복사·읽기의 원본이 될 수 없음(타깃에 copySource 표시 없음, 화면 패스, 압축 포맷,
        /// 저장 텍스처·복사 받는 쪽이 아닌 텍스처).
        COPY_SOURCE,
        /// MISMATCH: 입력 첨부가 서브패스와 맞지 않음 — 조각 셰이더의 YR_INPUT_ATTACHMENTS 마스크가 그 서브패스의 inputMask 와 다름(파이프라인),
        /// 또는 세트의 INPUT_ATTACHMENT 자리에 사슬을 주지 않았거나 개수가 그 서브패스의 입력 수와 다름(세트).
        INPUT_ATTACHMENTS,
        /// UNSUPPORTED: 장치·인스턴스의 API 판이 그 기능에 모자람(RAY_QUERY: Vulkan 1.2 미만, D3D12 셰이더 모델 6.5 미만).
        API_VERSION,
        /// UNSUPPORTED: 그 기능의 장치 확장이 없음(RAY_QUERY: Vulkan VK_KHR_acceleration_structure·ray_query·deferred_host_operations).
        DEVICE_EXTENSION,
        /// UNSUPPORTED: 판·확장은 있는데 기능 비트가 꺼져 있음(RAY_QUERY: Vulkan accelerationStructure·rayQuery·bufferDeviceAddress·컴퓨트 큐,
        /// D3D12 RaytracingTier 1.1 미만).
        DEVICE_FEATURE,
        /// UNSUPPORTED: 장치가 이 포맷을 그 표본 수의 타깃으로 쓰지 못함(Graphics::supportsFormat(f, COLOR_TARGET·DEPTH_TARGET, samples)).
        FORMAT_MULTISAMPLE,
        /// UNSUPPORTED: 표본 수가 1 보다 큰 패스의 타깃에 받지 않는 것을 줌 — 본체가 남지 않는 타깃의 LoadOp::LOAD(keepSamples 없음,
        /// yr_gfx_pass.h RenderPassCreationOptions::sampleCount).
        MULTISAMPLE_TARGET,
        /// UNSUPPORTED: 이 장치가 그 resolve 모드를 못 함 — 색 ColorResolve::SAMPLE_ZERO(GfxFeature::COLOR_RESOLVE_SAMPLE_ZERO 거짓),
        /// 깊이 DepthResolve::NEAREST·FARTHEST(GfxFeature::DEPTH_RESOLVE_MODES 거짓), 또는 셰이더 resolve 에 쓸 다중 표본 읽기가 그 표본 수에서 안 됨.
        RESOLVE_MODE,
        /// INVALID_ARGUMENT: 타깃 공유(ColorTarget·DepthTarget::shareFrom)가 맞지 않음 — 원본이 빈 핸들·화면 패스·사슬 서브패스, 그 타깃 없음,
        /// 크기·표본 수·포맷 다름, keepSamples 없이 만든 MSAA 본체, 원본이 켜지 않은 용도(표본 1 의 sampledAfter·copySource).
        SHARED_TARGET,
        /// INVALID_ARGUMENT: 정수 포맷(R32_UINT·R32_SINT·RG32_UINT·RGBA32_UINT) 색 타깃에 블렌딩을 켬(spec-04r G10c — 정수는 블렌딩이 없음).
        INTEGER_BLEND,
        /// MISMATCH(세트): 샘플 텍스처 자리의 셰이더 샘플 타입(ShaderSetLayout::sampleType — texture2D·utexture2D·itexture2D)과 묶은 텍스처
        /// 포맷의 타입(formatBaseType)이 다름(spec-04r G10c). 정수 텍스처를 샘플러와 짝지어 거르는 셰이더는 도구(yr_shaderc)가 굽지 않습니다.
        SAMPLE_TYPE,
        /// UNSUPPORTED: 가속 구조가 장치 한도를 넘음 — TLAS capacity 가 GfxLimits::maxAccelInstances, BLAS 삼각형 수가 maxAccelPrimitives 보다 큼(spec-19).
        ACCEL_SIZE,
        /// INVALID_ARGUMENT(씬): 시간 기반 계단 없애기(투영 지터 View3D::setJitter·TemporalAA)를 표본 수 > 1(MSAA) 타깃과 함께 켬(spec-09c Q13 —
        /// 둘 다 계단을 없애는 것이라 윗단이 하나를 고름). 엔진은 어느 쪽도 몰래 끄지 않습니다.
        TEMPORAL_MULTISAMPLE,
        /// NO_SHADER_BLOB: 이 백엔드 대상의 블롭을 벗긴 컨테이너(spec-26 — Release·내보내기 판의 백엔드별 배열·곁 팩, ShaderBlob::stripped).
        /// 다른 백엔드용으로 벗긴 것을 연 것입니다(블롭 없음: <대상>). 이 원인이 없는 NO_SHADER_BLOB 은 원래 그 대상으로 굽지 못한 셰이더입니다.
        /// 다른 블롭으로 조용히 넘어가지 않습니다.
        BLOB_STRIPPED,
        /// INVALID_ARGUMENT(씬): 접촉 그림자(LitScreenSpace::CONTACT_SHADOW)를 광선 그림자(LitShadowMode::RAY_QUERY·RAY_MASK)와 함께 켬(spec-09c Q9 —
        /// 광선 그림자가 이미 치우침·뜬 그림자 없이 맞게 내므로 그림자 맵 판에만 곱함, 윗단이 고름). LitPipeline::create 가 조용히 false.
        CONTACT_RAY_SHADOW,
        /// GPU 측정 없음(spec-29 GT): 빌드 스위치 YERM_GPU_PROFILE 이 꺼진 판.
        GPU_PROFILE_BUILD_OFF,
        /// GPU 측정 없음: 측정 모듈 yr_gpuprofile 을 못 찾음·못 올림·진입 실패(판이 다름 등 — 로그에 까닭).
        GPU_PROFILE_MODULE,
        /// GPU 측정 없음: 실행 중 꺼짐(Context::setGpuProfile(false), 기본).
        GPU_PROFILE_DISABLED,
        /// GPU 측정 없음: 장치·큐가 시각 질의를 못 함(Vulkan 그래픽스 큐 timestampValidBits 0 등).
        TIMESTAMP_QUERY,
        /// GPU 측정 일부 없음: 그래픽스 초기화 뒤에 모듈을 올려 필요한 확장·기능이 장치에 없음.
        GPU_PROFILE_LATE,
        /// GPU 측정 구간 없음: 한 노드의 구간 칸이 찼음(그 구간만 빠짐).
        GPU_PROFILE_SCOPE_FULL,
        /// GPU 측정 통계 없음: 장치·드라이버가 파이프라인 통계 질의를 못 함(Vulkan pipelineStatisticsQuery 없음·GL ARB_pipeline_statistics_query
        /// 없음·GLES·WebGPU·WebGL, Vulkan 서브패스는 inheritedQueries 없음).
        PIPELINE_STATISTICS,
        /// GPU 측정 통계 없음: 구간 줄은 통계를 재지 않음(같은 종류 질의를 겹쳐 열 수 없어 노드만 — spec-29 GT ②).
        GPU_PROFILE_SCOPE_STATS,
        /// GPU 측정 구간 없음: 이 백엔드는 패스 안에서 시각을 못 찍음(WebGPU 는 패스 앞뒤 timestampWrites 만, WebGL 은 경과 시간
        /// 질의를 겹쳐 열 수 없음 — spec-29 GT ②c). 구간 줄을 만들지 않고 모듈이 한 번 로그로 알림.
        GPU_PROFILE_SCOPE_IN_PASS,
        /// 디버그 이름 없음(spec-29 GT ③): 이 백엔드·장치가 자원 이름·패스 표시를 못 함(WebGL, KHR_debug 없는 GL·GLES, VK_EXT_debug_utils
        /// 없는 Vulkan 등). Context::gpuDebugNames 가 돌려줌.
        GPU_DEBUG_NAMES,
        /// GPU 클럭 없음(spec-29 GT 비교 판): 비교 판이 아니거나 클럭을 못 읽음(win NVIDIA 의 NVML 만 — 그 밖의 GPU·플랫폼, nvml.dll 없음).
        /// GpuProfile::clockReason 이 돌려줌.
        GPU_PROFILE_CLOCK,
        /// 프레임 캡처 없음(spec-65 FC, GpuCapture 의 함수들이 돌려줌): 빌드 스위치 YERM_GPU_CAPTURE 가 꺼진 판.
        GPU_CAPTURE_BUILD_OFF,
        /// 프레임 캡처 없음: 캡처 모듈 yr_gpucapture 를 못 찾음·못 올림·진입 실패, 또는 이 플랫폼에 아직 없음.
        GPU_CAPTURE_MODULE,
        /// 프레임 캡처 거절: 이미 열렸거나 걸어 둔 캡처가 있음(한 번에 하나).
        GPU_CAPTURE_BUSY,
        /// 프레임 캡처: 닫을 것이 없음, 또는 걸어 둔 것이 시작하지 못하고 거둬짐(end·그래프 파괴).
        GPU_CAPTURE_NOT_OPEN,
        /// 프레임 캡처를 버림: 잡는 도중 디바이스를 잃음(파일을 쓰지 않음).
        GPU_CAPTURE_DEVICE_LOST,
        /// 프레임 캡처 실패: 파일을 못 씀(경로·폴더·디스크).
        GPU_CAPTURE_WRITE,
        /// UNSUPPORTED: 사슬 MSAA 를 못 함(GfxFeature::CHAIN_MULTISAMPLE 거짓 — 다중 표본 텍스처·표본 단위 셰이딩이 없거나 그 백엔드가 아직 안 함,
        /// spec-04q G9c). 엔진은 표본 수를 내리지 않습니다(윗단이 사슬 없이 G9a 꼴로 그림).
        CHAIN_MULTISAMPLE,
        /// 텍스처 타깃(spec-38 GB①, RenderPassCreationOptions::ColorTarget::texture·DepthTarget::texture)이 맞지 않음:
        /// INVALID_ARGUMENT — 텍스처가 renderTarget 으로 만들지 않음, 포맷이 타깃 칸의 format 과 다름, layer·mip 이 범위 밖, 함께 못 쓰는 표시
        /// (copySource·keepSamples·shareFrom, 표본 수 > 1), 사슬 첨부에 텍스처를 줌, renderTarget 텍스처를 storage 로도 만듦.
        /// UNSUPPORTED — renderTarget 을 3D 텍스처로 만듦. 크기가 그 밉과 다르면 이것이 아니라 INVALID_ARGUMENT·TARGET_SIZE 입니다.
        TEXTURE_TARGET,
        /// UNSUPPORTED: 밉 생성(spec-38 GB②, TextureCreationOptions::generateMips)을 못 함 — 압축·정수·깊이 포맷, 3D 텍스처, 장치가 그 포맷으로
        /// 밉을 못 만듦(Graphics::supportsFormat(f, GENERATE_MIPS) 거짓).
        MIP_GENERATION,
        /// UNSUPPORTED: 스텐실 읽기(spec-38 GB④, DepthTarget::stencilSampledAfter·TextureCreationOptions::stencilSampledAfter)를 못 함 —
        /// GfxFeature::STENCIL_SAMPLING 거짓(GLES 3.0·WebGL2), 표본 수 > 1(스텐실은 resolve 하지 않음), 사슬 첨부.
        /// 스텐실이 없는 포맷(D32_FLOAT)에 표시하면 이것이 아니라 INVALID_ARGUMENT 입니다.
        STENCIL_SAMPLING,
        /// UNSUPPORTED(씬): 그 기능의 모듈을 짓지 않은 판(spec-61 — LitPipeline::create 의 고급 꼴은 빌드 옵션 YERM_LIGHT3D_ADVANCED).
        NOT_BUILT,
    };

    /// 장치 한도(spec-19). Graphics::limits 로 묻습니다. 장치를 만들 때 한 번 채우고 그 뒤 바뀌지 않으며, 백엔드의 생성·기록 검사도
    /// 같은 칸을 씁니다(넘으면 그 칸의 GfxReason). 디바이스가 없거나 그 기능이 없는 백엔드는 0 입니다(컴퓨트가 없으면 저장 버퍼·디스패치·
    /// 작업 묶음 칸, RAY_QUERY 가 없으면 가속 구조 칸). max 는 그 값까지 됨, min 은 그 값의 배수여야 함입니다.
    struct GfxLimits {
        /// 저장 버퍼 칸(바인딩 하나 = StorageBufferCreationOptions::size) 최대 바이트(STORAGE_BUFFER_SIZE).
        uint64_t maxStorageBufferBinding = 0;
        /// 저장 버퍼 하나 전체(동적이면 칸 간격 × 칸 수) 최대 바이트(STORAGE_BUFFER_SIZE). D3D11·D3D12 는 VRAM 에 따른 리소스 크기 상한입니다.
        uint64_t maxStorageBufferTotal = 0;
        /// 유니폼 버퍼 칸 최대 바이트(UNIFORM_BUFFER_SIZE).
        uint32_t maxUniformBufferBinding = 0;
        /// 동적 저장·유니폼 버퍼의 칸 간격 정렬(칸 크기를 이 배수로 올려 칸 간격이 됨).
        uint32_t minStorageBufferOffsetAlignment = 0;
        uint32_t minUniformBufferOffsetAlignment = 0;
        /// 텍스처 너비·높이(2D·2D 배열), 3D 한 변, 큐브 한 변, 배열 층 수(TEXTURE_SIZE).
        uint32_t maxTexture2D = 0;
        uint32_t maxTexture3D = 0;
        uint32_t maxTextureCube = 0;
        uint32_t maxTextureArrayLayers = 0;
        /// 렌더 타깃(패스) 너비·높이(TARGET_SIZE).
        uint32_t maxTargetWidth = 0;
        uint32_t maxTargetHeight = 0;
        /// 색·깊이 타깃 표본 수 비트 마스크(표본 수 s 가 되면 비트 s — 1·2·4·8 만). 어느 포맷으로도 그 수를 못 하면 비트가 없습니다(MULTISAMPLE).
        /// 포맷마다는 Graphics::supportsFormat(f, usage, samples) 로 묻습니다.
        uint32_t colorSampleCounts = 0;
        uint32_t depthSampleCounts = 0;
        /// ComputePass::dispatch 의 축마다 그룹 수(넘으면 알리고 건너뜀).
        uint32_t maxDispatchGroups[3] = {};
        /// 작업 묶음(셰이더 local_size) 축마다 크기, 곱(호출 수), 공유 메모리(shared) 바이트.
        uint32_t maxWorkgroupSize[3] = {};
        uint32_t maxWorkgroupInvocations = 0;
        uint32_t maxWorkgroupSharedBytes = 0;
        /// 샘플러 비등방(SamplerCreationOptions::maxAnisotropy 는 이 값으로 줄여 씀). 비등방이 없으면 1.
        uint32_t maxAnisotropy = 0;
        /// 정점 속성 수와 정점 간격 바이트(VERTEX_INPUT_LIMIT).
        uint32_t maxVertexAttributes = 0;
        uint32_t maxVertexStride = 0;
        /// TLAS 인스턴스 수(createTlas capacity)와 BLAS 하나의 삼각형 수(GfxFeature::RAY_QUERY).
        uint32_t maxAccelInstances = 0;
        uint64_t maxAccelPrimitives = 0;
        /// RenderPass::drawIndirect 의 drawCount·drawIndirectCount 의 maxDrawCount 상한(spec-34 IBb). 하나씩 부르는 백엔드는 UINT32_MAX.
        uint32_t maxDrawIndirectCount = 0;
        /// 자원 표(TextureTable) 하나의 칸 수 상한(spec-34 IBc, TextureTableCreationOptions::slotCount). GfxFeature::TEXTURE_TABLE 이 거짓이면 0.
        uint32_t maxTextureTableSlots = 0;
    };

    /// 준고급 기능. Graphics::supports 로 묻습니다. 새 값은 맨 뒤에.
    enum class GfxFeature : uint32_t {
        /// 렌더 패스 사슬(RenderPassChain, yr_gfx_pass.h)이 렌더 패스 하나로 엮임: Vulkan(서브패스 + 입력 첨부), GLES3(framebuffer fetch,
        /// EXT_shader_framebuffer_fetch). 거짓이어도 사슬은 폴백(서브패스마다 패스, 입력은 같은 픽셀 텍스처 읽기)으로 돕니다.
        SUBPASS,
        GEOMETRY_SHADER,
        TESSELLATION,
        COMPUTE,
        /// 결합 샘플러(ShaderResourceType::COMBINED_SAMPLER). Vulkan·GL 계열만.
        COMBINED_SAMPLER,
        /// 저장 버퍼(StorageBuffer). COMPUTE 가 있는 백엔드에 있습니다.
        STORAGE_BUFFER,
        /// 한 번의 그리기로 여러 레이어·큐브 면을 고르기(패스 생성의 단순 옵션).
        LAYERED_RENDERING,
        CUBE_ARRAY,
        /// 점 그리기(Topology::POINT_LIST).
        POINT_LIST,
        /// 저장 텍스처(TextureCreationOptions::storage). 포맷마다는 supportsFormat(f, STORAGE·STORAGE_READ_WRITE) 로 묻습니다.
        /// 2D 배열(image2DArray)·밉 단위 묶기(ShaderResourceSetCreationOptions::storageTextureMips)도 이 기능에 듭니다(spec-04r G10 —
        /// Vulkan·D3D11·D3D12·GL·WebGPU). GLES 3.0·WebGL2 는 거짓.
        STORAGE_TEXTURE,
        /// 병렬 기록 노드(GfxGraph::setParallel)가 실제로 다른 스레드에서 기록함. 거짓이면 병렬 표시를 무시하고 직렬로 돕니다(결과는 같음).
        /// 기록 스레드가 0 개(GraphicsConfig::recordThreads)여도 거짓입니다.
        PARALLEL_RECORDING,
        /// ray query(spec-09a RT2): 가속 구조(AccelerationStructure)와 #pragma yr_ray_query 셰이더. Vulkan(1.2 이상 + 확장·기능 비트)·D3D12
        /// (RaytracingTier 1.1 + SM 6.5)만 참이 될 수 있습니다. 거짓이면 가속 구조·그 셰이더 모듈 생성이 UNSUPPORTED 이고 lastReason 이
        /// API_VERSION·DEVICE_EXTENSION·DEVICE_FEATURE(Vulkan·D3D12) 또는 NOT_IMPLEMENTED(그 밖의 백엔드)입니다.
        RAY_QUERY,
        /// 깊이 resolve 의 DepthResolve::NEAREST·FARTHEST(spec-04q G9b). SAMPLE_ZERO 는 늘 됩니다. GLES 3.0·WebGL2 는 거짓(blit 이라 모드를 못 고름).
        /// Vulkan 은 depthStencilResolve(1.2·VK_KHR_depth_stencil_resolve)가 그 모드를 하면 고정 기능, 아니면 셰이더 resolve 입니다.
        DEPTH_RESOLVE_MODES,
        /// 색 resolve 의 ColorResolve::SAMPLE_ZERO(셰이더 resolve, spec-04q G9b). GLES 3.0·WebGL2 는 거짓(다중 표본 텍스처가 없음).
        COLOR_RESOLVE_SAMPLE_ZERO,
        /// 3D 저장 텍스처(TextureType::TEXTURE_3D + TextureCreationOptions::storage, 셰이더의 image3D — spec-09b RT3a). STORAGE_TEXTURE 가
        /// 있는 백엔드(Vulkan·D3D11·D3D12·GL·WebGPU)는 참, GLES 3.0·WebGL2 는 거짓입니다. 3D 샘플링은 모든 백엔드가 됩니다.
        STORAGE_TEXTURE_3D,
        /// 사슬 MSAA(spec-04q G9c, RenderPassChainCreationOptions::sampleCount > 1): 다중 표본 첨부·입력(#pragma yr_input_multisample 셰이더가
        /// 표본마다 읽음)·사슬 끝 resolve. 표본 단위 셰이딩이 있어야 합니다. 거짓이면 sampleCount > 1 사슬이 UNSUPPORTED·CHAIN_MULTISAMPLE.
        /// G9c-a 에서는 Vulkan 만 참이 될 수 있습니다(나누는 백엔드는 G9c-b, GLES fetch 길은 G9c-c, WebGL2 는 늘 거짓).
        CHAIN_MULTISAMPLE,
        /// 다중 간접 그리기(spec-34 IBb): RenderPass::drawIndirect·drawIndirectCount 의 여러 그리기가 명령 하나로 나감. 거짓이어도 백엔드가 하나씩
        /// 불러 결과는 같습니다(D3D11·대개 WebGPU·Vulkan multiDrawIndirect 없음). 환경 YR_INDIRECT_FALLBACK=1 이면 장치를 만들 때 끔(시험).
        MULTI_DRAW_INDIRECT,
        /// 개수 버퍼(spec-34 IBb): drawIndirectCount 가 GPU 가 정한 수만 그림. 거짓이면 늘 maxDrawCount 개를 부릅니다(안 쓴 칸 0 은 쓰는 쪽).
        /// Vulkan(1.2 drawIndirectCount)·D3D12·GL 4.6·WebGPU(multi-draw-indirect 기능이 있을 때 — 간격이 인자 구조체 크기일 때만, 다르면 최대 수
        /// 폴백). YR_INDIRECT_FALLBACK=1 이면 끔.
        DRAW_INDIRECT_COUNT,
        /// 간접 인자의 firstInstance ≠ 0(spec-34 IBb, 인스턴스 속성으로 읽는 기록 번호 길). 거짓이면 0 이 아닌 값의 결과가 정해지지 않습니다.
        /// Vulkan drawIndirectFirstInstance·WebGPU indirect-first-instance 가 장치 기능이고, D3D11·D3D12·GL 4.6 은 늘 참입니다.
        INDIRECT_FIRST_INSTANCE,
        /// 자원 표(spec-34 IBc, TextureTable·#pragma yr_texture_table 셰이더). Vulkan(1.2 runtimeDescriptorArray·shaderSampledImageArrayNonUniformIndexing·
        /// descriptorBindingVariableDescriptorCount)·D3D12(바인딩 Tier 2 이상)만 참이 될 수 있습니다. 거짓이면 표·그 셰이더 모듈 생성이
        /// UNSUPPORTED 이고 lastReason 이 DEVICE_FEATURE(Vulkan·D3D12) 또는 NOT_IMPLEMENTED(그 밖의 백엔드 — 윗단은 세트 판 셰이더로)입니다.
        TEXTURE_TABLE,
        /// 스텐실 읽기(spec-38 GB④): D24_UNORM_S8_UINT 깊이 타깃의 스텐실 면을 셰이더가 utexture2D(set) 로 texelFetch(...).r 해 읽음
        /// (RenderPassCreationOptions::DepthTarget::stencilSampledAfter → RenderPass::stencilTarget(), 깊이 텍스처 타깃은
        /// TextureCreationOptions::stencilSampledAfter → Texture::stencil()). Vulkan·D3D11·D3D12·GL·WebGPU 참, GLES 3.0·WebGL2 거짓.
        /// D3D11 은 보기가 스텐실을 .g 에 두므로 패스 끝에 엔진이 R8_UINT 텍스처로 옮겨 그것을 돌려줍니다(그 패스마다 작은 그리기 하나).
        STENCIL_SAMPLING,
    };

    // =====================================================================
    // 포맷
    // =====================================================================

    /// 텍스처·렌더 타깃 포맷. 이름은 성분 + 비트 + 해석(UNORM·SNORM·UINT·SINT·FLOAT·SRGB)입니다.
    /// 실제로 올릴 수 있게 된 포맷만 둡니다. **새 값은 맨 뒤에** 붙입니다.
    enum class TextureFormat : uint32_t {
        /// 없음(TargetLayout 의 빈 칸 등).
        NONE,
        RGBA8_UNORM,
        RGBA8_SRGB,
        /// 스왑체인용.
        BGRA8_UNORM,
        /// 스왑체인용.
        BGRA8_SRGB,
        R8_UNORM,
        RG8_UNORM,
        RGBA16_FLOAT,
        R32_FLOAT,
        D24_UNORM_S8_UINT,
        D32_FLOAT,
        /// 아래는 블록 압축 포맷입니다. 샘플링(FormatUsage::SAMPLED)만 되고, 장치마다 다르니 supportsFormat 으로 묻습니다.
        /// 데이터 크기·밉 규칙은 TextureCreationOptions::data 에 있습니다.
        /// 4×4 블록 8바이트, 성분 R 하나(BC4·RGTC1).
        BC4_UNORM,
        /// 4×4 블록 16바이트, RGBA(BPTC).
        BC7_UNORM,
        BC7_SRGB,
        /// 4×4 블록 8바이트, 성분 R 하나(11비트 정밀도로 풀림).
        EAC_R11_UNORM,
        /// 4×4 블록 16바이트, RGBA(ETC2 색 + EAC 알파).
        ETC2_RGBA8_UNORM,
        ETC2_RGBA8_SRGB,
        /// 4×4 블록 16바이트, RGBA(LDR).
        ASTC_4X4_UNORM,
        ASTC_4X4_SRGB,
        /// 반정밀도 2성분(spec-09b RT3a — 얇은 법선 타깃·모션 벡터). 샘플링은 모든 백엔드, 색 타깃은 GLES·WebGL 에서 RGBA16_FLOAT 와 같은
        /// 확장(EXT_color_buffer_half_float·EXT_color_buffer_float)에 달려 supportsFormat(f, COLOR_TARGET) 로 묻습니다. 저장 텍스처는 아님.
        RG16_FLOAT,
        /// 정수 포맷(spec-04r G10c — ID 고르기 타깃 등). 값은 정수 그대로 오가고 필터·블렌딩·MSAA 가 없습니다:
        /// - 색 타깃: 지우기 값은 ColorTarget::clearUint(R32_SINT 는 비트 그대로), 블렌딩을 켜면 INVALID_ARGUMENT·INTEGER_BLEND, 표본 수 1 만
        ///   (supportsFormat(f, COLOR_TARGET, 2 이상) 거짓).
        /// - 샘플링: 셰이더의 utexture2D·itexture2D(ShaderSetLayout::sampleType)를 texelFetch 로만 읽습니다. 샘플 타입이 다른 자리에 묶으면
        ///   MISMATCH·SAMPLE_TYPE. 텍스처 데이터는 리틀 엔디언 32비트 정수(RG32_UINT 는 R, G 순).
        /// - 저장 텍스처: uimage2D(r32ui·rg32ui)·iimage2D(r32i). 원자 연산은 아직 없습니다.
        /// - 복사·읽기: 바이트 그대로(CopyTarget::format 도 그 포맷).
        /// GLES 3.0·WebGL2 도 색 타깃·샘플링이 됩니다(저장 텍스처는 없음). supportsFormat 으로 포맷·쓰임마다 묻습니다.
        R32_UINT,
        R32_SINT,
        RG32_UINT,
        /// 128비트(float 넷의 비트를 담는 데이터 텍스처 — 저장 버퍼가 없는 백엔드의 헤어 등). 위와 같은 규칙이고 저장 텍스처는 아님.
        RGBA32_UINT,
    };

    /// 포맷을 어디에 쓰는가. Graphics::supportsFormat 로 묻습니다.
    enum class FormatUsage : uint32_t {
        /// 셰이더에서 샘플링.
        SAMPLED,
        /// 색 타깃.
        COLOR_TARGET,
        /// 깊이·스텐실 타깃.
        DEPTH_TARGET,
        /// 저장 텍스처로 쓰기만 하거나 읽기만 함(셰이더의 writeonly·readonly).
        /// 저장 두 가지는 셰이더 이미지 포맷(ShaderImageFormat: RGBA8_UNORM·R8_UNORM·RG8_UNORM·RGBA16_FLOAT·R32_FLOAT·R32_UINT·R32_SINT·
        /// RG32_UINT)만 참이 될 수 있습니다.
        /// 장치가 되더라도 나머지(BGRA8·깊이 등)는 엔진 셰이더로 묶을 수 없어 저수준 접근으로 씁니다.
        STORAGE,
        /// 저장 텍스처로 한 디스패치 안에서 읽고 씀(한정자 없음). 백엔드마다 좁습니다(WebGPU 는 R32_FLOAT 만, D3D 는 R32 밖이 장치 능력에 달림).
        STORAGE_READ_WRITE,
        /// 밉 생성(spec-38 GB②, TextureCreationOptions::generateMips·TransferPass::generateMips). 압축·정수·깊이 포맷은 늘 거짓이고, 나머지는
        /// 장치가 그 포맷을 거르고 쓸 수 있어야 합니다(Vulkan 선형 blit 이나 그게 안 되면 색 타깃 — 그리기 길, D3D11 MIP_AUTOGEN, GL·GLES·WebGL 필터 + 색 타깃, D3D12·WebGPU 색 타깃 —
        /// 예: GLES·WebGL 의 R32_FLOAT 는 거짓). 표본 수는 1 만.
        GENERATE_MIPS,
    };

    /// 블록 하나의 바이트 수. 비압축 포맷은 1×1 블록이라 텍셀 하나의 바이트 수입니다. NONE·열거형 밖은 0.
    uint32_t formatBytes(TextureFormat format);
    /// 블록의 너비(텍셀). 비압축은 1, 압축은 4 입니다. NONE·열거형 밖은 0.
    uint32_t formatBlockWidth(TextureFormat format);
    /// 블록의 높이(텍셀). 비압축은 1, 압축은 4 입니다. NONE·열거형 밖은 0.
    uint32_t formatBlockHeight(TextureFormat format);
    /// 블록 압축 포맷인가(BC4_UNORM ~ ASTC_4X4_SRGB).
    bool isCompressedFormat(TextureFormat format);
    /// 깊이(·스텐실) 포맷인가.
    bool isDepthFormat(TextureFormat format);
    /// 스텐실이 있는가.
    bool hasStencil(TextureFormat format);
    /// 셰이더가 읽는 값의 기본 타입(spec-04r G10c): R32_UINT·RG32_UINT·RGBA32_UINT 는 UINT, R32_SINT 는 INT, 나머지(깊이·압축 포함)는 FLOAT.
    /// 세트의 샘플 텍스처 자리(ShaderSetLayout::sampleType)와 대조합니다.
    ShaderBaseType formatBaseType(TextureFormat format);

    // =====================================================================
    // 고정 상태
    // =====================================================================

    enum class Topology : uint32_t {
        /// 준고급(GfxFeature::POINT_LIST). Vulkan 1.0·GLES 는 정점 셰이더가 gl_PointSize 를 써야 하는데, 셰이더 도구가 그런
        /// 셰이더를 D3D 로 굽지 못하고 컨테이너로 검사할 수도 없어 지금은 모든 백엔드에서 UNSUPPORTED 입니다.
        POINT_LIST,
        LINE_LIST,
        LINE_STRIP,
        TRIANGLE_LIST,
        TRIANGLE_STRIP,
    };

    enum class CompareOp : uint32_t {
        NEVER,
        LESS,
        EQUAL,
        LTE,
        GREATER,
        NE,
        GTE,
        ALWAYS,
    };

    enum class StencilOp : uint32_t {
        KEEP,
        ZERO,
        REPLACE,
        PLUS1_CLAMP,
        MINUS1_CLAMP,
        INVERT,
        PLUS1_WRAP,
        MINUS1_WRAP,
    };

    enum class BlendOperator : uint32_t {
        ADD,
        SUBTRACT,
        REVERSE_SUBTRACT,
        MINIMUM,
        MAXIMUM,
    };

    enum class BlendFactor : uint32_t {
        ZERO,
        ONE,
        SRC_COLOR,
        ONE_MINUS_SRC_COLOR,
        DST_COLOR,
        ONE_MINUS_DST_COLOR,
        SRC_ALPHA,
        ONE_MINUS_SRC_ALPHA,
        DST_ALPHA,
        ONE_MINUS_DST_ALPHA,
        CONSTANT_COLOR,
        ONE_MINUS_CONSTANT_COLOR,
        CONSTANT_ALPHA,
        ONE_MINUS_CONSTANT_ALPHA,
        SRC_ALPHA_SATURATE,
        SRC1_COLOR,
        ONE_MINUS_SRC1_COLOR,
        SRC1_ALPHA,
        ONE_MINUS_SRC1_ALPHA,
    };

    /// ALL 은 D3D·WebGPU 에 해당 상태가 없어, 그 백엔드는 이 파이프라인의 그리기를 건너뜁니다.
    enum class Culling : uint32_t {
        NONE,
        BACK,
        FRONT,
        ALL,
    };

    /// 엔진 규약은 CLOCKWISE(머리 주석). 반대 감김 메시를 그대로 쓸 때만 바꿉니다.
    enum class FrontFace : uint32_t {
        CLOCKWISE,
        COUNTER_CLOCKWISE,
    };

    struct DepthStencilTesting {
        /// 역 Z 라 GREATER 가 기본입니다.
        CompareOp comparison = CompareOp::GREATER;
        bool depthTest = false;
        bool depthWrite = false;
        /// 깊이 바이어스(그림자 여드름 막기 등). 깊이 = 깊이 + 상수 × (깊이 형식의 최소 단위) + 기울기 × (삼각형의 최대 깊이 기울기)이고,
        /// clamp 가 0 이 아니면 바이어스의 크기를 그 값으로 자릅니다(부호 같음). 셋 다 0 이면 끔. 역 Z 라 멀리 미는 쪽은 음수입니다.
        /// 상수는 D3D·WebGPU 에서 정수로 반올림됩니다. clamp 는 GLES3·WebGL2 와 Vulkan 의 depthBiasClamp 기능이 없는 기기에서 무시됩니다.
        /// 유한하지 않으면 INVALID_ARGUMENT.
        float depthBiasConstant = 0.0f;
        float depthBiasSlope = 0.0f;
        float depthBiasClamp = 0.0f;
        bool stencilTest = false;
        struct StencilWorks {
            StencilOp onFail = StencilOp::KEEP;
            StencilOp onDepthFail = StencilOp::KEEP;
            StencilOp onPass = StencilOp::KEEP;
            CompareOp compare = CompareOp::ALWAYS;
            uint32_t reference = 0;
            uint32_t writeMask = 0xff;
            uint32_t compareMask = 0xff;
        } stencilFront, stencilBack;
    };

    struct AlphaBlend {
        BlendOperator colorOp = BlendOperator::ADD;
        BlendOperator alphaOp = BlendOperator::ADD;
        BlendFactor srcColorFactor = BlendFactor::ONE;
        BlendFactor dstColorFactor = BlendFactor::ZERO;
        BlendFactor srcAlphaFactor = BlendFactor::ONE;
        BlendFactor dstAlphaFactor = BlendFactor::ZERO;

        constexpr bool operator==(const AlphaBlend& o) const {
            return colorOp == o.colorOp && alphaOp == o.alphaOp
                && srcColorFactor == o.srcColorFactor && dstColorFactor == o.dstColorFactor
                && srcAlphaFactor == o.srcAlphaFactor && dstAlphaFactor == o.dstAlphaFactor;
        }
        constexpr bool operator!=(const AlphaBlend& o) const { return !(*this == o); }
        /// 덮어쓰기(블렌드 없음).
        static constexpr AlphaBlend overwrite() { return AlphaBlend{}; }
        static constexpr AlphaBlend normal() {
            return AlphaBlend{ BlendOperator::ADD, BlendOperator::ADD, BlendFactor::SRC_ALPHA, BlendFactor::ONE_MINUS_SRC_ALPHA,
                               BlendFactor::ONE, BlendFactor::ONE_MINUS_SRC_ALPHA };
        }
        /// 미리 곱한 알파.
        static constexpr AlphaBlend pma() {
            return AlphaBlend{ BlendOperator::ADD, BlendOperator::ADD, BlendFactor::ONE, BlendFactor::ONE_MINUS_SRC_ALPHA,
                               BlendFactor::ONE, BlendFactor::ONE_MINUS_SRC_ALPHA };
        }
    };

    /// 색 쓰기 마스크(PipelineCreationOptions::colorWriteMask)의 비트. 꺼진 성분은 타깃에 쓰지 않습니다(블렌드 결과도).
    constexpr uint8_t COLOR_WRITE_R = 1;
    constexpr uint8_t COLOR_WRITE_G = 2;
    constexpr uint8_t COLOR_WRITE_B = 4;
    constexpr uint8_t COLOR_WRITE_A = 8;
    constexpr uint8_t COLOR_WRITE_ALL = 0xf;

    /// 파이프라인이 그릴 타깃의 배치. 패스 객체 대신 이 값으로 파이프라인을 만듭니다(Vulkan 은 이 값으로
    /// 호환 렌더 패스를 만들어 둠, D3D12·WebGPU 는 타깃 포맷 그대로). 패스는 자기 배치를 이 값으로 내줍니다(G3).
    struct TargetLayout {
        /// 색 타깃 상한. 모든 백엔드의 공통 보장(Vulkan·GLES3·WebGL2 최소 4)입니다.
        static constexpr uint32_t MAX_COLOR_TARGETS = 4;

        /// 앞에서부터 채우고 나머지는 NONE. 하나도 없어도 됩니다(깊이만 그리기).
        /// 사슬 서브패스(chain 이 0 이 아님)는 칸 번호가 사슬 첨부 번호(셰이더의 출력 location)라 빈 칸이 있을 수 있습니다.
        /// WebGPU 는 표본당 색 타깃 바이트 합이 32 를 넘으면 생성이 실패합니다.
        TextureFormat color[MAX_COLOR_TARGETS] = { TextureFormat::RGBA8_UNORM, TextureFormat::NONE, TextureFormat::NONE, TextureFormat::NONE };
        /// 깊이·스텐실 포맷. 없으면 NONE.
        TextureFormat depthStencil = TextureFormat::NONE;
        /// 표본 수 1·2·4·8(패스의 RenderPassCreationOptions::sampleCount, 색·깊이 모두 같은 수). 파이프라인의 래스터 표본 수이기도 합니다.
        /// 1 밖이면 색·깊이 포맷마다 Graphics::supportsFormat(f, 쓰임, samples) 가 참이어야 합니다(아니면 UNSUPPORTED, MULTISAMPLE·FORMAT_MULTISAMPLE).
        /// 사슬 서브패스는 아직 1 만 됩니다(G9c).
        uint32_t samples = 1;
        /// 사슬 서브패스 번호. chain 이 0 이면 0 이어야 합니다(아니면 MISMATCH, SUBPASS).
        uint32_t subpass = 0;
        /// 사슬 배치 번호. RenderPassChain::pass(k).targetLayout() 이 채웁니다(같은 첨부 포맷·서브패스 구성의 사슬은 같은 번호 —
        /// 그 파이프라인은 그런 사슬 어디에나 씀). 0 이면 보통 패스입니다. 손으로 채우지 않습니다.
        uint32_t chain = 0;

        constexpr bool operator==(const TargetLayout& o) const {
            for(uint32_t i = 0; i < MAX_COLOR_TARGETS; ++i) { if(color[i] != o.color[i]) { return false; } }
            return depthStencil == o.depthStencil && samples == o.samples && subpass == o.subpass && chain == o.chain;
        }
        constexpr bool operator!=(const TargetLayout& o) const { return !(*this == o); }
    };

    // =====================================================================
    // 정점
    // =====================================================================

    /// 정점 속성 성분의 저장 타입. 셰이더 쪽 타입(float·int·uint)과의 대응은 normalized 가 정합니다.
    /// 8·16비트 3성분은 D3D·WebGPU 에 없어 UNSUPPORTED 입니다(4성분으로 채우십시오).
    enum class VertexType : uint32_t {
        F32,
        I8,
        I16,
        I32,
        U8,
        U16,
        U32,
    };

    /// 정점 속성 하나.
    struct VertexAttribute {
        /// 셰이더의 location.
        uint32_t location;
        /// 정점(인스턴스) 시작에서의 바이트 위치.
        uint32_t offset;
        /// 성분 수 1~4.
        uint32_t components;
        VertexType type;
        /// 정수 타입을 [0, 1](부호 없음)·[-1, 1](부호 있음) 실수로 읽습니다. 셰이더 쪽은 float 여야 합니다.
        /// false 면 정수 타입은 셰이더에서 int·uint 로 읽습니다. F32 에서는 뜻이 없습니다.
        bool normalized;
    };

    // =====================================================================
    // 핸들 공통
    // =====================================================================

    namespace detail {
        /// 백엔드가 생성 함수 끝에 결과를 남깁니다(Graphics::lastResult·backendResult 가 읽음). 원인은 NONE 이 됩니다.
        void setGfxResult(GfxResult result, int64_t backend = 0);
        /// 원인과 함께 남깁니다(Graphics::lastReason 이 읽음). 백엔드 고유 값은 0 이 됩니다.
        void setGfxResult(GfxResult result, GfxReason reason);

        /// Texture::updateRegion 의 인자 검사(spec-38 GB③, 모든 백엔드 공통). 텍스처 모양(밉 0 크기·z·층 수·밉 수·포맷)과 사각형이 맞으면
        /// true 와 함께 *rowSize(사각형 한 행 — 압축은 블록 행 — 의 빈틈 없는 바이트), *rows(행 수 — 압축은 블록 행)를 채웁니다. 원본의 행 사이는
        /// rowBytes 가 0 이면 *rowSize, 아니면 rowBytes(*rowSize 이상이어야 함). 3D 는 layer 를 그 밉의 z 조각으로 봅니다.
        bool checkTextureRegion(TextureFormat format, uint32_t width0, uint32_t height0, uint32_t depth0, uint32_t layers, uint32_t mips, bool volume,
                                uint32_t layer, uint32_t mip, uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint32_t rowBytes,
                                uint32_t* rowSize, uint32_t* rows);

        /// 지금 스레드를 tick 스레드로 정합니다. Context 가 Graphics::init 전에 부릅니다.
        void setGfxTickThread() noexcept;
        /// 지금 스레드가 tick 스레드인가(YR_GFX_TICK_ONLY 가 씀).
        bool onGfxTickThread() noexcept;
        /// tick 이 아닌 스레드에서 금지 함수를 불렀다고 알립니다(YR_DEBUG_ALERT).
        void alertOffTickThread(const char* what);

#if YR_GPU_DEBUG_NAMES
        /// 디버그 이름 칸(spec-29 GT): 63 바이트까지 복사(넘으면 자름 — UTF-8 글자 가운데서 자르지 않음), 널 끝.
        class DebugName {
        public:
            void set(StringView name) noexcept;
            const char* cStr() const noexcept { return text; }
            bool empty() const noexcept { return text[0] == 0; }
        private:
            char text[64] = {};
        };
#endif

        /// 백엔드 리소스 객체의 머리. 백엔드 객체가 이것을 첫 멤버(기반)로 두고, 핸들은 이 포인터를 듭니다.
        struct GfxObject {
            uint32_t refs = 1;
            mutable bool staleLogged = false;   // 잃은 디바이스의 핸들을 묶었다고 이미 남겼음(detail::logStaleHandle — 객체마다 한 번, spec-62)
#if YR_GPU_DEBUG_NAMES
            /// 자원 디버그 이름(spec-29 GT ③ — 핸들 setDebugName). 백엔드가 원래 핸들에 달고, 나중에 만드는 것(링 사본 등)에도 다시 닮.
            DebugName debugName;
#endif
#if YR_GPU_CAPTURE
            /// 캡처가 자원을 가리키는 번호(spec-65 FC). 객체를 만들 때마다 +1 — 주소는 다시 쓰여 가릴 수 없음. 생성은 tick 전용.
            static inline uint32_t lastCaptureSerial = 0;
            uint32_t captureSerial = ++lastCaptureSerial;
#endif
        };

#if YR_GPU_PROFILE
        /// 백엔드: 객체의 디버그 이름이 바뀜(setDebugName 직후 tick 스레드) — 지금 있는 원래 핸들 모두에 측정 모듈로 이름을 닮(③).
        void gfxDebugNameChanged(GfxObject* o) noexcept;
#endif

        /// 리소스 핸들의 공통 기반. 카운터는 객체 안에 있고, 해제(disposeValue)는 각 핸들이 백엔드에 넘깁니다.
        template<class D>
        class GfxHandle : public Shared<D, GfxObject*> {
            friend Shared<D, GfxObject*>;
        public:
            static constexpr GfxObject* NONE = nullptr;
        public:
            /// 디버그 이름(spec-29 GT ③): 디버거 캡처(RenderDoc·PIX 등)에 이 이름으로 보이게 백엔드의 원래 핸들에 답니다(생성 뒤 앱이 부름 —
            /// 생성 옵션 칸·자동 이름은 없음). 측정 모듈이 있을 때만 닮(없거나 백엔드가 못 하면 Context::gpuDebugNames 가 까닭).
            /// 프레임 캡처(spec-65 FC)의 자원 표에도 이 이름이 나옵니다. 63 바이트까지(넘으면 자름). tick 스레드에서.
            /// 빌드 스위치 YR_GPU_PROFILE·YR_GPU_CAPTURE 가 모두 꺼지면 noop.
#if YR_GPU_DEBUG_NAMES
            void setDebugName(StringView name) noexcept {
                if(!this->get()) return;
                this->get()->debugName.set(name);
#   if YR_GPU_PROFILE
                gfxDebugNameChanged(this->get());
#   endif
            }
            const char* debugName() const noexcept { return this->get() ? this->get()->debugName.cStr() : ""; }
#else
            void setDebugName(StringView) noexcept {}
            const char* debugName() const noexcept { return ""; }
#endif
        protected:
            GfxHandle() = default;
            explicit GfxHandle(GfxObject* o) : Shared<D, GfxObject*>(o) {}
        private:
            // 카운터는 원자적이 아니라 tick 전용입니다. 병렬 기록 콜백 안에서 복사·해제하면 알리지만(디버그) 진행은 막지 못합니다.
            uint32_t retainOwner() {
#ifndef NDEBUG
                if(!onGfxTickThread()) alertOffTickThread("graphics handle copy");
#endif
                return ++this->get()->refs;
            }
            uint32_t dropOwner() {
#ifndef NDEBUG
                if(!onGfxTickThread()) alertOffTickThread("graphics handle release");
#endif
                return --this->get()->refs;
            }
            uint32_t countOwners() const { return this->get()->refs; }
        };
    }

/// 병렬 기록 콜백에서 부르면 안 되는 함수(yr_gfx_resource.h 머리의 스레드 절)의 머리에 둡니다. 디버그 빌드에서 tick 스레드가 아니면
/// 알리고 ret 를 돌려주며 빠집니다(void 함수는 인자 없이). 릴리스에서는 아무것도 하지 않습니다. 백엔드·엔진 내부용입니다.
#ifndef NDEBUG
#   define YR_GFX_TICK_ONLY(...) do { if(!::yr::detail::onGfxTickThread()) { ::yr::detail::alertOffTickThread(__func__); return __VA_ARGS__; } } while(0)
#else
#   define YR_GFX_TICK_ONLY(...) ((void)0)
#endif

#define YR_GFX_HANDLE_BODY(Name)                                        \
    public:                                                             \
        Name() = default;                                               \
    private:                                                            \
        friend class Graphics;                                          \
        friend class PresentGraph;   /* 화면 패스·그 깊이 타깃 */       \
        friend class GfxLowLevel;                                       \
        friend Shared<Name, detail::GfxObject*>;                        \
        explicit Name(detail::GfxObject* o) : GfxHandle(o) {}           \
        /** 지연 해제 목록에 넣습니다. 링크된 백엔드가 정의합니다. */   \
        void disposeValue();

    // =====================================================================
    // 메시
    // =====================================================================

    /// 메시 정점의 위치 형식(MeshCreationOptions::positionFormat). 광선 기법의 가속 구조(spec-09a RT2)가 정점 버퍼에서 위치를 읽는
    /// 꼴이고, Vulkan·D3D12 가속 구조가 둘 다 받는 것만 둡니다. 래스터 그리기는 이 값을 보지 않습니다(파이프라인의 정점 속성이 정함).
    enum class MeshPositionFormat : uint8_t {
        /// float 셋(12B).
        FLOAT3,
        /// float 둘(8B, z = 0).
        FLOAT2,
        /// 부호 있는 정규화 16비트 넷(8B, w 는 보지 않음).
        SNORM16X4,
        /// 부호 있는 정규화 16비트 둘(4B, z = 0).
        SNORM16X2,
    };

    struct MeshCreationOptions {
        /// 정점 데이터. 고정 메시는 필수, 갱신 가능 메시는 nullptr 이면 비어서 시작합니다.
        const void* vertices = nullptr;
        /// 정점 수(갱신 가능 메시는 용량).
        uint32_t vertexCount = 0;
        /// 정점 하나의 바이트 수.
        uint32_t vertexStride = 0;
        /// 인덱스 데이터. 없으면 nullptr(인덱스 없는 메시, 인스턴스 데이터 등).
        const void* indices = nullptr;
        /// 인덱스 수(갱신 가능 메시는 용량).
        uint32_t indexCount = 0;
        /// 인덱스 하나의 바이트 수. 2 또는 4. 인덱스가 없으면 무시합니다.
        uint32_t indexSize = 2;
        /// true 면 한 번 올리고 바꾸지 않습니다(GPU 전용 메모리). false 면 update 로 바꿀 수 있습니다(CPU 가 쓰는 메모리의 링 사본).
        bool fixed = true;
        /// 정점 안 위치의 바이트 위치와 형식. 가속 구조를 만들 때(spec-09a RT2) 읽고, 그때 오프셋 + 형식 크기 ≤ vertexStride 를 봅니다.
        /// 지금 생성은 이 둘을 보지 않습니다(인스턴스 데이터처럼 위치가 없는 메시도 기본값 그대로 만듦). 기본 0·FLOAT3.
        uint32_t positionOffset = 0;
        MeshPositionFormat positionFormat = MeshPositionFormat::FLOAT3;
        /// 컴퓨트가 쓰는 메시(spec-58 AN4 스키닝 출력). 켜면 Graphics::meshStorage 가 같은 버퍼를 쓰는(writable) 저장 버퍼로도 내주고, 컴퓨트
        /// 노드가 쓴 내용은 그 노드 끝에서 정점·인덱스 입력에 보입니다(노드 끝 장벽). 배치는 MeshByteLayout 그대로(정점 뒤 4 바이트로 올린 인덱스).
        /// fixed 여야 하고(CPU 가 바꾸지 않음, 아니면 UNSUPPORTED·WRITABLE_UPDATE), vertices 는 nullptr 이면 0 으로 시작합니다(인덱스는 그대로 올림).
        /// 컴퓨트가 없는 백엔드(GLES 3.0·WebGL 2)는 UNSUPPORTED·RESOURCE_TYPE. 크기가 저장 버퍼 한도를 넘으면 UNSUPPORTED·STORAGE_BUFFER_SIZE.
        bool gpuWritable = false;
    };

    /// 메시 버퍼 한 벌의 바이트 배치(Mesh::byteLayout). 정점 [0, vertexStride × vertexCount), 그 뒤 4 바이트로 올린 indexOffset 부터 인덱스
    /// indexSize × indexCount 바이트이고 전체가 size 바이트(4 의 배수)입니다. 개수는 생성 때의 용량입니다. ComputePass::copyMesh 가 이
    /// 배치 그대로 옮기므로, 광선 기법의 맞은 점 셰이딩(spec-09b RT3b 기하 풀)이 위치(positionOffset·positionFormat)와 인덱스를 읽습니다.
    struct MeshByteLayout {
        uint32_t vertexStride = 0;
        uint32_t vertexCount = 0;
        /// 인덱스 영역 시작. 인덱스가 없으면 0.
        uint32_t indexOffset = 0;
        /// 인덱스 하나의 바이트 수(2·4). 인덱스가 없으면 0.
        uint32_t indexSize = 0;
        uint32_t indexCount = 0;
        uint32_t positionOffset = 0;
        MeshPositionFormat positionFormat = MeshPositionFormat::FLOAT3;
        uint32_t size = 0;
    };

    /// 정점 + 인덱스. 인스턴스 데이터도 인덱스 없는 메시로 넘깁니다.
    class Mesh : public detail::GfxHandle<Mesh> {
        YR_GFX_HANDLE_BODY(Mesh)
    public:
        /// 갱신 가능 메시의 내용을 통째로 바꿉니다. 개수는 생성 때 용량 이하이고, 그리기 범위도 이 개수가 됩니다.
        /// 이후에 기록하는 그리기부터 보이고, GPU 가 아직 읽는 이전 내용은 그대로 둡니다(링 사본, 늘리고 기다리는 규칙은
        /// UniformBuffer::update 와 같음).
        /// 고정 메시·용량 초과는 false(아무것도 바꾸지 않음).
        bool update(const void* vertices, uint32_t vertexCount, const void* indices = nullptr, uint32_t indexCount = 0);
        /// 갱신 가능 메시의 정점 [firstVertex, firstVertex + vertexCount) 와 인덱스 [firstIndex, firstIndex + indexCount) 를 바꿉니다.
        /// 그리기 개수는 그대로이고, 두 범위는 지금 그리기 개수 안이어야 합니다. 개수 0 인 쪽은 건드리지 않습니다.
        /// update 와 같은 규칙(이후 기록하는 그리기부터 보임, 바꾸지 않은 부분은 그대로). 고정 메시·범위 밖은 false(아무것도 바꾸지 않음).
        bool updateRange(const void* vertices, uint32_t firstVertex, uint32_t vertexCount,
            const void* indices = nullptr, uint32_t firstIndex = 0, uint32_t indexCount = 0);
        /// 생성 때 올린 데이터의 전송이 끝났는가(갱신 가능 메시는 늘 true). 끝나기 전에도 묶어 그릴 수 있고,
        /// 그 그리기를 제출하기 직전에 필요하면 CPU 가 기다립니다. 묶음 안에서 만들어 아직 제출하지 않았으면 false.
        bool isUploaded() const;
        /// 버퍼 바이트 배치(MeshByteLayout, ComputePass::copyMesh 가 옮기는 꼴). 빈 핸들이면 알린 뒤 모두 0. 지금은 RAY_QUERY 백엔드
        /// (Vulkan·D3D12)만이고 나머지는 알린 뒤 모두 0 입니다(copyMesh 와 함께 후반 RT3e 가 넓힘).
        MeshByteLayout byteLayout() const;
        /// 디바이스를 잃어 비워진 메시를 제자리에 다시 만듭니다(spec-62). 이 핸들의 복사본도 모두 되살아납니다. 새 디바이스가 준비된 뒤
        /// (DeviceListener::onDeviceRestored 부터) 부릅니다. 잃은 메시가 아니거나 만들지 못하면 false(그대로).
        bool recreate(const MeshCreationOptions& opts);
    };

    // =====================================================================
    // 유니폼 버퍼
    // =====================================================================

    struct UniformBufferCreationOptions {
        /// 칸 하나의 바이트 수.
        uint32_t size = 0;
        /// 칸 수. 동적 UBO(셰이더의 YR_DYNAMIC_UBO)면 그리기마다 칸을 고르고(G3 의 bind), 정적이면 1 이어야 합니다.
        uint32_t count = 1;
        /// 셰이더의 DYNAMIC_UBO 자리에 묶을 버퍼인가.
        bool dynamic = false;
        /// true 면 initialData 를 한 번 올리고 바꾸지 않습니다. false 면 update 로 바꿉니다(CPU 가 쓰는 메모리의 링 사본).
        bool fixed = false;
        /// 처음 내용(size × count 바이트). 고정이면 필수, 갱신 가능이면 nullptr 이면 0 으로 시작합니다.
        const void* initialData = nullptr;
    };

    class UniformBuffer : public detail::GfxHandle<UniformBuffer> {
        YR_GFX_HANDLE_BODY(UniformBuffer)
    public:
        /// 칸 index 의 [offset, offset + size) 를 바꿉니다. size 0 이면 칸 끝까지.
        /// 이후에 기록하는 그리기부터 보이고, GPU 가 아직 읽는 이전 내용은 그대로 둡니다. 사본이 모두 쓰이는 중이면
        /// 상한(Graphics::MAX_RING_COPIES)까지 사본을 늘리고, 그다음엔 가장 먼저 끝날 사본을 CPU 가 기다립니다.
        /// 바꾸지 않은 부분은 이전 내용 그대로입니다. 고정 버퍼·범위 밖은 false(아무것도 바꾸지 않음).
        bool update(const void* data, uint32_t index = 0, uint32_t offset = 0, uint32_t size = 0);
        /// 칸 [first, first + count) 를 통째로 바꿉니다. 칸 i 는 data + srcStride × (i - first) 에서 칸 크기만큼 읽습니다
        /// (srcStride 0 이면 칸 크기, 0 이 아니면 칸 크기 이상). 칸마다 update 를 부른 것과 결과가 같고, 사본 고르기는 한 번입니다.
        /// update 와 같은 규칙(이후 기록하는 그리기부터 보임, 바꾸지 않은 칸은 그대로). count 0 이면 아무것도 바꾸지 않고 true.
        /// 고정 버퍼·범위 밖은 false(아무것도 바꾸지 않음).
        bool updateRange(const void* data, uint32_t first, uint32_t count, uint32_t srcStride = 0);
        /// Mesh::isUploaded 와 같습니다(갱신 가능 버퍼는 늘 true).
        bool isUploaded() const;
    };

    // =====================================================================
    // 저장 버퍼
    // =====================================================================

    /// 준고급(GfxFeature::STORAGE_BUFFER). 셰이더의 STATIC_STORAGE·DYNAMIC_STORAGE 자리에 묶습니다.
    /// 그래픽스 셰이더는 readonly 로만 읽습니다(정점 끌어오기 등). 정점·인덱스 입력으로 쓰려면 gpuWritable 메시를 만들고
    /// Graphics::meshStorage 로 그 버퍼를 저장 버퍼로 받습니다(spec-58 AN4).
    /// CPU 로 읽어 오기는 Graphics::readback, GPU 위 복사는 TransferPass::copy 입니다(복사·읽기 절).
    struct StorageBufferCreationOptions {
        /// 칸 하나의 바이트 수(4 의 배수).
        uint32_t size = 0;
        /// 칸 수. 동적(셰이더의 YR_DYNAMIC_SSBO)이면 바인딩 때 칸을 고르고, 정적이면 1 이어야 합니다.
        uint32_t count = 1;
        /// 셰이더의 DYNAMIC_STORAGE 자리에 묶을 버퍼인가.
        bool dynamic = false;
        /// 셰이더가 쓰는(readonly 가 아닌) 자리에 묶을 수 있는가. false 면 readonly 자리에만 묶습니다. 쓰는 버퍼도 readonly 자리에 묶을 수 있습니다.
        bool writable = false;
        /// true 면 initialData 를 한 번 올리고 CPU 가 바꾸지 않습니다. false 면 update 로 바꿉니다(UniformBuffer 와 같은 링 사본).
        /// writable 과 함께 false 일 수 없습니다(UNSUPPORTED, GfxReason::WRITABLE_UPDATE).
        bool fixed = true;
        /// 간접 인자(RenderPass::drawIndirect·ComputePass::dispatchIndirect 의 args)로 읽을 수 있는가(spec-34 IBa). 내용은 아래 인자
        /// 구조체(DrawIndirectArgs 등)를 이어 놓은 것이고, 컴퓨트가 쓰면(writable·fixed) 그 노드 끝에서, CPU 가 쓰면(fixed = false) 다음
        /// 제출부터 간접 읽기에 보입니다. 한 노드 안에서 쓰고 바로 간접으로 읽는 길은 없습니다(쓰는 노드와 읽는 노드를 나눔).
        bool indirect = false;
        /// 처음 내용(size × count 바이트). nullptr 이면 0 으로 시작합니다.
        const void* initialData = nullptr;
    };

    /// 간접 그리기 인자 하나(인덱스 없는 메시·널 메시, 16 바이트). Vulkan·D3D·GL·WebGPU 의 공통 배치 그대로입니다(spec-34 IBa).
    /// 셰이더가 쓸 때는 uint 넷을 같은 순서로 씁니다. 번호에 시작 값이 더해지는지는 DrawItem 주석과 같습니다.
    struct DrawIndirectArgs {
        uint32_t vertexCount = 0;
        uint32_t instanceCount = 0;
        uint32_t firstVertex = 0;
        uint32_t firstInstance = 0;
    };

    /// 간접 그리기 인자 하나(인덱스 메시, 20 바이트). vertexOffset 은 인덱스 값에 더하는 정점 번호입니다.
    struct DrawIndexedIndirectArgs {
        uint32_t indexCount = 0;
        uint32_t instanceCount = 0;
        uint32_t firstIndex = 0;
        int32_t vertexOffset = 0;
        uint32_t firstInstance = 0;
    };

    /// 간접 디스패치 인자 하나(작업 묶음 수, 12 바이트).
    struct DispatchIndirectArgs {
        uint32_t x = 0;
        uint32_t y = 0;
        uint32_t z = 0;
    };

    class StorageBuffer : public detail::GfxHandle<StorageBuffer> {
        YR_GFX_HANDLE_BODY(StorageBuffer)
    public:
        /// UniformBuffer::update 와 같습니다. 고정 버퍼(쓰는 버퍼 포함)·범위 밖은 false(아무것도 바꾸지 않음).
        bool update(const void* data, uint32_t index = 0, uint32_t offset = 0, uint32_t size = 0);
        /// UniformBuffer::updateRange 와 같습니다.
        bool updateRange(const void* data, uint32_t first, uint32_t count, uint32_t srcStride = 0);
        /// Mesh::isUploaded 와 같습니다.
        bool isUploaded() const;
        /// 디바이스를 잃어 비워진 버퍼를 제자리에 다시 만듭니다(Mesh::recreate 와 같음). 처음 내용(initialData)을 준 고정 버퍼에 씁니다 —
        /// 갱신 가능 버퍼와 처음 내용 없이 만든 고정 버퍼는 엔진이 되살립니다(DeviceLostPolicy::RECREATE). dynamic·fixed 가 다르거나 있던
        /// writable·indirect 가 빠졌으면 이미 만든 세트·쓰는 쪽과 맞지 않아 false.
        bool recreate(const StorageBufferCreationOptions& opts);
    };

    // =====================================================================
    // 샘플러
    // =====================================================================

    enum class Filter : uint32_t {
        NEAREST,
        LINEAR,
    };

    /// 경계 색 자르기는 GLES3·WebGPU 에 없어 두지 않습니다.
    enum class AddressMode : uint32_t {
        REPEAT,
        MIRRORED_REPEAT,
        CLAMP_TO_EDGE,
    };

    struct SamplerCreationOptions {
        Filter magFilter = Filter::LINEAR;
        Filter minFilter = Filter::LINEAR;
        Filter mipFilter = Filter::LINEAR;
        AddressMode addressU = AddressMode::CLAMP_TO_EDGE;
        AddressMode addressV = AddressMode::CLAMP_TO_EDGE;
        AddressMode addressW = AddressMode::CLAMP_TO_EDGE;
        /// 1 이면 이방성 없음. 장치 상한을 넘으면 상한으로 줄입니다.
        uint32_t maxAnisotropy = 1;
        float minLod = 0.0f;
        float maxLod = 1000.0f;
        /// 깊이 비교 샘플러(그림자). 셰이더에서는 sampler2DShadow 류로 씁니다.
        bool compare = false;
        CompareOp compareOp = CompareOp::GREATER;

        constexpr bool operator==(const SamplerCreationOptions& o) const {
            return magFilter == o.magFilter && minFilter == o.minFilter && mipFilter == o.mipFilter
                && addressU == o.addressU && addressV == o.addressV && addressW == o.addressW
                && maxAnisotropy == o.maxAnisotropy && minLod == o.minLod && maxLod == o.maxLod
                && compare == o.compare && (!compare || compareOp == o.compareOp);
        }
        constexpr bool operator!=(const SamplerCreationOptions& o) const { return !(*this == o); }
    };

    /// 샘플러. 같은 옵션으로 만들면 엔진이 같은 객체를 돌려줍니다(샘플러 한도 대비).
    class Sampler : public detail::GfxHandle<Sampler> {
        YR_GFX_HANDLE_BODY(Sampler)
    };

    // =====================================================================
    // 텍스처
    // =====================================================================

    enum class TextureType : uint32_t {
        TEXTURE_2D,
        /// 면 6장. 면 순서는 +X, -X, +Y, -Y, +Z, -Z.
        CUBE,
        /// 같은 크기·포맷·밉의 2D 층 arrayLayers 장. 셰이더에서는 sampler2DArray(texture2DArray)로 읽습니다.
        /// 층 수 한도는 장치마다 다릅니다(넘으면 UNSUPPORTED, TEXTURE_SIZE. 최소 보장은 256 — WebGPU 기본 한도).
        TEXTURE_2D_ARRAY,
        /// 3D(너비 × 높이 × depth 칸, spec-09b RT3a). 셰이더에서는 sampler3D(texture3D)로 읽고 하드웨어 삼선형으로 거릅니다. 압축 포맷은
        /// 안 되고(UNSUPPORTED, FORMAT_SAMPLED) 한 변의 한도는 장치마다입니다(넘으면 UNSUPPORTED, TEXTURE_SIZE — 최소 보장 2048, WebGPU
        /// 기본 한도). 저장 텍스처(image3D)는 GfxFeature::STORAGE_TEXTURE_3D 일 때만입니다. 복사의 원본은 z 조각 하나씩입니다
        /// (TransferPass::copy 의 layer, spec-04r G10b). Graphics::readback(Texture) 의 직접 원본은 아닙니다(UNSUPPORTED, COPY_SOURCE).
        TEXTURE_3D,
    };

    struct TextureCreationOptions {
        TextureType type = TextureType::TEXTURE_2D;
        /// 깊이 포맷은 renderTarget 일 때만 됩니다(아니면 UNSUPPORTED, DEPTH_TEXTURE — 데이터에서 올리는 깊이 텍스처는 없음).
        TextureFormat format = TextureFormat::RGBA8_UNORM;
        uint32_t width = 0;
        uint32_t height = 0;
        /// 밉 수준 수(1 이상). 데이터에 모든 수준이 들어 있어야 합니다(generateMips 면 밉 0 만).
        uint32_t mipLevels = 1;
        /// TEXTURE_2D_ARRAY 의 층 수(1 이상). 다른 타입은 1 이어야 합니다(큐브의 면 6 은 타입이 정함). 아니면 INVALID_ARGUMENT.
        uint32_t arrayLayers = 1;
        /// TEXTURE_3D 의 깊이(z 칸 수, 1 이상). 다른 타입은 1 이어야 합니다(아니면 INVALID_ARGUMENT). 밉 m 의 깊이는 max(1, depth >> m)
        /// 이고 밉 수 한도는 너비·높이·깊이 중 가장 큰 것으로 셉니다.
        uint32_t depth = 1;
        /// 텍셀 데이터. 행 사이 패딩 없이, 면(큐브)·층(배열)마다 밉 0, 1, … 순서로 이어 붙입니다. 3D 는 밉 0, 1, … 마다 z 조각 0, 1, …
        /// 을 행 우선으로 붙입니다. 필수입니다(storage·updatable 이면 nullptr 이면 0 으로 시작, renderTarget 이면 nullptr 이면 내용이 정해지지 않음 —
        /// 깊이 포맷은 nullptr 이어야 함).
        ///
        /// 압축 포맷(isCompressedFormat)은 블록 단위입니다.
        /// - 밉 0 의 너비·높이는 블록 크기(4)의 배수여야 합니다(아니면 INVALID_ARGUMENT).
        /// - 밉 m 의 크기는 비압축과 같이 max(1, width >> m) × max(1, height >> m) 텍셀입니다.
        /// - 밉 m 의 데이터는 ceil(w/4) × ceil(h/4) 블록 × formatBytes 바이트이고, 블록 행 사이 패딩이 없습니다.
        ///   4 보다 작은 밉도 블록 하나를 다 채웁니다(남는 텍셀은 쓰이지 않음).
        /// - 저장 텍스처로 쓰지 못합니다(UNSUPPORTED, FORMAT_STORAGE). 렌더 타깃 포맷으로도 쓰지 못합니다(FORMAT_COLOR_TARGET).
        /// - 장치가 샘플링하지 못하면 UNSUPPORTED, FORMAT_SAMPLED 입니다.
        const void* data = nullptr;
        /// 세트를 만들 때 샘플러를 생략하면 쓰는 샘플러. 비어 있으면 SamplerCreationOptions{} 의 샘플러입니다.
        Sampler defaultSampler;
        /// 저장 텍스처(준고급 GfxFeature::STORAGE_TEXTURE)로도 씀: 세트의 STORAGE_TEXTURE 자리에 묶어 컴퓨트 셰이더가 씁니다. 다른 노드에서 샘플링해도 됩니다.
        /// 2D·2D 배열(셰이더의 image2DArray, spec-04r G10)·3D(GfxFeature::STORAGE_TEXTURE_3D)만 되고(큐브는 UNSUPPORTED, STORAGE_TEXTURE_TYPE),
        /// 밉은 몇 개든 됩니다. 세트에는 밉 하나를 묶습니다(ShaderResourceSetCreationOptions::storageTextureMips — 배열은 층 통째, 3D 는 z 통째).
        /// 다른 노드에서 샘플링하면 텍스처 통째(모든 밉·층)입니다. 포맷은 supportsFormat(f, STORAGE) 여야 합니다(FORMAT_STORAGE).
        bool storage = false;
        /// 패스 타깃으로도 씀(spec-38 GB①): RenderPassCreationOptions::ColorTarget::texture(색 포맷)·DepthTarget::texture(깊이 포맷)에 주고
        /// (layer, mip) 하나에 그립니다. 2D·큐브·2D 배열만 되고(3D 는 UNSUPPORTED, TEXTURE_TARGET), storage 와 함께 쓰지 못합니다
        /// (INVALID_ARGUMENT, TEXTURE_TARGET). 포맷은 supportsFormat(f, COLOR_TARGET·DEPTH_TARGET) 여야 하고(FORMAT_COLOR_TARGET·
        /// FORMAT_DEPTH_TARGET), 샘플링도 되어야 합니다(FORMAT_SAMPLED). 모든 밉·층은 패스 밖에서 늘 셰이더가 읽는 상태라 다른 노드에서 바로
        /// 세트에 넣어 읽습니다(그 패스를 든 노드를 선행으로 거는 것은 윗단). 깊이 포맷 텍스처는 세트에서 깊이 값(float)으로 읽힙니다.
        bool renderTarget = false;
        /// 밉 생성(spec-38 GB②): data 는 면(큐브)·층(배열)마다 밉 0 만 이어 붙이고, 올릴 때 밉 1 ~ mipLevels-1 을 2×2 박스(홀수 크기는 가장자리
        /// 텍셀을 다시 씀)로 채웁니다. sRGB 는 선형에서 평균합니다. 결과는 백엔드마다 조금 다를 수 있습니다(고정 기능·blit·그리기 셰이더).
        /// TransferPass::generateMips 로 다시 채울 수도 있습니다(renderTarget·storage 로 밉 0 에 쓴 뒤 등). data 가 nullptr 이면(renderTarget·storage)
        /// 올릴 때는 채우지 않습니다. 2D·큐브·2D 배열만 되고 포맷은 supportsFormat(f, GENERATE_MIPS) 여야 합니다(아니면 UNSUPPORTED, MIP_GENERATION).
        bool generateMips = false;
        /// 부분 갱신(spec-38 GB③): Texture::updateRegion 으로 (층, 밉) 의 사각형을 바꿀 수 있음. 모든 타입·색 포맷(압축은 블록 경계)이고,
        /// renderTarget·storage·generateMips 와 함께 써도 됩니다. 깊이 포맷은 받지 않습니다(UNSUPPORTED, DEPTH_TEXTURE). 기본은 불변(false).
        bool updatable = false;
        /// 스텐실 읽기(spec-38 GB④, 준고급 GfxFeature::STENCIL_SAMPLING): renderTarget 인 D24_UNORM_S8_UINT 텍스처의 스텐실 면도 셰이더가 읽음 —
        /// Texture::stencil() 이 그 보기(utexture2D, .r 이 스텐실)를 돌려줍니다. 패스 밖 상태는 깊이 면과 같습니다(늘 셰이더 읽기).
        /// renderTarget 이 아니거나 스텐실이 없는 포맷이면 INVALID_ARGUMENT, 기능이 없으면 UNSUPPORTED·STENCIL_SAMPLING.
        bool stencilSampledAfter = false;
    };

    class Texture : public detail::GfxHandle<Texture> {
        YR_GFX_HANDLE_BODY(Texture)
    public:
        uint32_t width() const;
        uint32_t height() const;
        bool isUploaded() const;
        /// updatable 텍스처의 (layer, mip) 에서 사각형 [x, x + width) × [y, y + height) 를 data 로 바꿉니다(spec-38 GB③). layer 는 2D 배열의 층,
        /// 큐브의 면, 3D 의 그 밉 z 조각(2D 는 0). data 는 행 우선이고 행 사이가 rowBytes 바이트입니다(0 이면 빈틈 없음 — width × formatBytes,
        /// 압축 포맷은 블록 행 하나). 압축 포맷은 x·y 가 블록(4)의 배수, width·height 는 블록의 배수이거나 밉 끝까지여야 합니다.
        /// data 는 엔진의 스테이징으로 옮기고 바로 돌아옵니다(부른 뒤 곧 다시 써도 됨). GPU 복사는 그래픽스 큐 순서로 다음 제출 앞에 실립니다:
        /// 이미 낸 일은 이전 내용을, 이후에 내는 일(노드 기록 중에 부르면 그 노드부터)은 새 내용을 봅니다. 밉은 다시 만들지 않습니다(generateMips
        /// 텍스처는 TransferPass::generateMips 로). 스트림(매 프레임 통째 갈기)도 이 함수로 밉 전체 사각형을 줍니다.
        /// 갱신 불가 텍스처·범위 밖·정렬 어긋남·data nullptr·width 나 height 0 은 false(아무것도 바꾸지 않음). tick 스레드에서 부릅니다(병렬 기록 콜백 안 금지).
        bool updateRegion(const void* data, uint32_t layer, uint32_t mip, uint32_t x, uint32_t y, uint32_t width, uint32_t height, uint32_t rowBytes = 0);
        /// stencilSampledAfter 로 만든 깊이 텍스처의 스텐실 보기(spec-38 GB④). 같은 리소스의 모든 층·밉이고, 세트에 2D 면 utexture2D,
        /// 2D 배열·큐브면 utexture2DArray(큐브는 면 6 층 — 정수 텍스처는 HLSL·WGSL 에서 큐브로 읽을 길이 없음)로 넣어 texelFetch(...).r 로 읽습니다. 그 표시가 없으면 빈 핸들. 쥐고 있는 동안 원래 텍스처도 살아 있습니다.
        Texture stencil() const;
        /// 디바이스를 잃어 비워진 텍스처를 제자리에 다시 만듭니다(spec-62). 이 핸들의 복사본과 이것을 든 세트가 모두 되살아납니다. 새 디바이스가
        /// 준비된 뒤(DeviceListener::onDeviceRestored 부터) 부릅니다. 세트가 읽는 꼴은 같아야 합니다: 타입(2D·배열·큐브·3D)과 셰이더가 읽는
        /// 성분 타입(실수·정수). 크기·밉·포맷은 달라도 됩니다. 잃은 텍스처가 아니거나, 꼴이 다르거나, 만들지 못하면 false(그대로).
        bool recreate(const TextureCreationOptions& opts);
    };

    // =====================================================================
    // 복사·읽기 (spec-04n G8)
    // =====================================================================
    //
    // 두 층을 따로 씁니다.
    //   복사: 패스 결과나 GPU 리소스를 **패스 밖 GPU 리소스**(CopyTarget)로 옮깁니다. 노드에 걸거나(PassGraph::copyColorAfter·copyDepthAfter,
    //         그 노드의 기록 끝) 복사 노드(TransferGraph)의 기록 콜백에서 합니다. 순서·배리어는 그래프의 선행 연결이 정합니다.
    //   읽기: 패스 밖 리소스(CopyTarget·저장 텍스처·저장 버퍼)를 **CPU 로** 가져옵니다(Graphics::readback). 비동기이고, 펜스가 지나면
    //         tick 의 읽기 펌프(PRIORITY_READBACK)가 콜백을 **꼭 한 번** 부릅니다(실패해도).
    // CPU 로 받으려면 복사 → 읽기를 잇습니다. 복사만 하면 GPU 위의 스냅숏 텍스처이고, 읽기만 하면 저장 리소스를 회수합니다.
    //
    // 읽기가 보는 값: **요청한 순간까지 낸 GPU 일**의 결과입니다. 같은 프레임 그래프가 아직 돌지 않았으면 그 결과는 들어 있지 않으니,
    // 그래프가 쓴 것은 다음 tick 에 요청합니다. 엔진은 요청 때 원본을 자기 중간 버퍼(링, 다시 씀)로 옮기는 GPU 복사를 내므로,
    // 콜백을 기다리는 동안 원본(CopyTarget 포함)을 다시 써도 결과는 바뀌지 않습니다.
    //
    // 깊이: 복사 층은 받는 쪽 포맷을 숨기지 않습니다(CopyTarget::format — 백엔드에 따라 변환 그리기로 바뀐 포맷). 읽기 층의 깊이 결과는
    // 모든 백엔드에서 float32 [0, 1](D32_FLOAT)이고 스텐실은 넣지 않습니다.
    // 압축 포맷·화면 패스는 원본이 될 수 없습니다(UNSUPPORTED, GfxReason::COPY_SOURCE).

    /// 받는 쪽의 종류.
    enum class CopyTargetKind : uint32_t {
        /// 선형 버퍼. 셰이더에 묶지 못하고, 읽기(readback)의 원본으로 씁니다.
        BUFFER,
        /// 샘플링되는 텍스처(CopyTarget::texture). GPU 위의 스냅숏입니다.
        TEXTURE,
        /// 이 백엔드에서 단계가 적은 쪽: 직접 복사가 되면 BUFFER, 깊이처럼 변환 그리기가 필요하면 TEXTURE(그리기 결과를 그대로 받음).
        /// 무엇을 골랐는지는 CopyTarget::kind 로 봅니다.
        AUTO,
    };

    /// 복사를 받는 패스 밖 GPU 리소스. Graphics::create*CopyTarget 이 원본을 보고 맞는 크기·포맷으로 만들고, 여러 번 다시 씁니다.
    /// 복사는 받는 쪽 크기만큼의 사각형(버퍼 원본이면 바이트 범위)을 옮깁니다.
    class CopyTarget : public detail::GfxHandle<CopyTarget> {
        YR_GFX_HANDLE_BODY(CopyTarget)
    public:
        /// BUFFER 또는 TEXTURE(AUTO 는 만들 때 정해짐).
        CopyTargetKind kind() const;
        /// 받는 쪽에 든 내용의 포맷. 원본과 같거나, 깊이 변환이면 바뀐 포맷입니다. 저장 버퍼에서 만든 것은 NONE.
        TextureFormat format() const;
        /// 텍셀 사각형의 너비·높이. 저장 버퍼에서 만든 것은 0.
        uint32_t width() const;
        uint32_t height() const;
        /// 저장 버퍼에서 만든 것의 바이트 수. 텍스처 원본은 0.
        uint64_t size() const;
        /// TEXTURE 종류면 세트에 넣어 읽을 텍스처(복사를 받은 뒤 셰이더 읽기 레이아웃). BUFFER 면 빈 핸들.
        Texture texture() const;
    };

    /// 읽기의 결과. 콜백 동안만 유효합니다(data 를 쥐고 있으려면 복사).
    struct ReadbackResult {
        /// OK 가 아니면 data 는 nullptr 입니다. 장치를 잃었으면 DEVICE_LOST, 원본이 맞지 않았으면 UNSUPPORTED·INVALID_ARGUMENT.
        GfxResult result = GfxResult::OK;
        /// 원본 포맷 그대로의 바이트, 행 사이 패딩 없이 꽉 채움(깊이는 float32). 버퍼 원본은 그 바이트 그대로.
        const void* data = nullptr;
        size_t size = 0;
        /// 텍셀 포맷. 깊이는 D32_FLOAT. 버퍼 원본은 NONE.
        TextureFormat format = TextureFormat::NONE;
        uint32_t width = 0;
        uint32_t height = 0;
        /// 한 행의 바이트 수(width × 텍셀 바이트). 버퍼 원본은 0.
        uint32_t rowBytes = 0;
    };

    /// 읽기 콜백. tick 의 읽기 펌프가 부릅니다. 콜백 안에서 새 읽기를 요청해도 됩니다.
    using ReadbackCallback = void (*)(const ReadbackResult& result, void* user);

    /// 읽기 요청의 표. Graphics::isReadbackDone 으로 콜백을 불렀는지 묻습니다. 0 은 빈 표입니다.
    struct ReadbackTicket {
        uint64_t id = 0;
    };

    // =====================================================================
    // 셰이더 모듈
    // =====================================================================

    struct ShaderModuleCreationOptions {
        /// 구운 컨테이너(.yrsh) 바이트(임베드 배열 또는 asset). 필요한 것은 생성 때 복사하므로 바로 놓아도 됩니다.
        const void* data = nullptr;
        size_t size = 0;
    };

    /// 셰이더 한 단계. 레이아웃·정점 입력 반영은 컨테이너에서 읽습니다.
    class ShaderModule : public detail::GfxHandle<ShaderModule> {
        YR_GFX_HANDLE_BODY(ShaderModule)
    public:
        ShaderStage stage() const;
    };

    // =====================================================================
    // 파이프라인
    // =====================================================================

    /// 지오메트리·테셀레이션 단계는 준고급이라 이 옵션에 없습니다(별도 인터페이스).
    ///
    /// 한 세트를 여러 단계가 쓰면 단계마다 같은 레이아웃(타입별 개수·읽기 전용 표시)으로 선언해야 합니다.
    /// 쓰지 않는 단계는 그 세트를 선언하지 않아도 됩니다. 어긋나면 MISMATCH 입니다.
    struct PipelineCreationOptions {
        /// 정점 흐름. 셰이더의 정점 입력 반영과 대조합니다(location·성분 수·기본 타입).
        const VertexAttribute* vertexAttributes = nullptr;
        uint32_t vertexAttributeCount = 0;
        uint32_t vertexStride = 0;
        /// 인스턴스 흐름. 없으면 개수 0.
        const VertexAttribute* instanceAttributes = nullptr;
        uint32_t instanceAttributeCount = 0;
        uint32_t instanceStride = 0;

        const ShaderModule* vertexShader = nullptr;
        const ShaderModule* fragmentShader = nullptr;

        Topology topology = Topology::TRIANGLE_LIST;
        DepthStencilTesting depthStencil;
        /// 색 타깃마다 하나(앞에서부터, 쓰지 않는 칸은 무시). 사슬 서브패스는 칸 번호가 사슬 첨부 번호입니다(colorWriteMask 도 같음).
        AlphaBlend alphaBlend[TargetLayout::MAX_COLOR_TARGETS];
        /// 색 타깃마다 쓰기 마스크(COLOR_WRITE_* 의 합, 앞에서부터, 쓰지 않는 칸은 무시). 4비트 밖이 켜져 있으면 INVALID_ARGUMENT.
        /// 타깃마다 다르면 블렌드처럼 독립 블렌드가 필요합니다(없으면 UNSUPPORTED, INDEPENDENT_BLEND). 조각 셰이더가 없는 파이프라인(깊이만
        /// 그리기)을 색 타깃이 있는 패스에 쓰려면 0 으로 두십시오(아니면 색 출력이 백엔드마다 정의되지 않음). 패스의 지우기에는 영향이 없습니다.
        uint8_t colorWriteMask[TargetLayout::MAX_COLOR_TARGETS] = { COLOR_WRITE_ALL, COLOR_WRITE_ALL, COLOR_WRITE_ALL, COLOR_WRITE_ALL };
        Culling cullMode = Culling::BACK;
        FrontFace frontFace = FrontFace::CLOCKWISE;
        float blendConstant[4] = {};
        /// 알파 투 커버리지: 조각 셰이더 색 출력 0 의 알파로 표본 커버리지 마스크를 정합니다(자르기 머티리얼의 가장자리를 MSAA 로 부드럽게).
        /// targets.samples 가 1 이면 무시합니다.
        bool alphaToCoverage = false;
        TargetLayout targets;
    };

    /// 그래픽스 파이프라인. 동적 상태는 뷰포트·가위뿐입니다(패스에서 정함, G3).
    class Pipeline : public detail::GfxHandle<Pipeline> {
        YR_GFX_HANDLE_BODY(Pipeline)
    };

    /// 준고급(GfxFeature::COMPUTE). 세트 배치와 push 크기는 모듈의 반영에서 읽습니다.
    struct ComputePipelineCreationOptions {
        /// 컴퓨트 단계 모듈(필수). 다른 단계면 INVALID_ARGUMENT 입니다.
        const ShaderModule* computeShader = nullptr;
    };

    /// 컴퓨트 파이프라인. ComputePass(yr_gfx_pass.h)에서 묶습니다.
    class ComputePipeline : public detail::GfxHandle<ComputePipeline> {
        YR_GFX_HANDLE_BODY(ComputePipeline)
    };

    // =====================================================================
    // 셰이더 리소스 세트
    // =====================================================================

    /// 세트 하나에 묶을 리소스. 각 배열의 길이는 레이아웃의 그 타입 개수와 같아야 합니다(다르면 MISMATCH).
    /// 세트는 최대 SHADER_SET_COUNT(4)개입니다(Vulkan 최소 보장, WebGPU 기본 maxBindGroups).
    struct ShaderResourceSetCreationOptions {
        /// 레이아웃 출처 1: 이 세트를 선언한 셰이더 하나와 세트 번호.
        const ShaderModule* shader = nullptr;
        uint32_t set = 0;
        /// 레이아웃 출처 2: 기술자 직접. nullptr 이 아니면 shader 는 보지 않습니다.
        const ShaderSetLayout* layout = nullptr;

        /// STATIC_UBO 자리(dynamic = false 로 만든 버퍼).
        const UniformBuffer* const* uniformBuffers = nullptr;
        uint32_t uniformBufferCount = 0;
        /// DYNAMIC_UBO 자리(dynamic = true 로 만든 버퍼). 칸은 바인딩 때 고릅니다(G3).
        const UniformBuffer* const* dynamicUniformBuffers = nullptr;
        uint32_t dynamicUniformBufferCount = 0;
        /// SAMPLED_TEXTURE 자리.
        const Texture* const* textures = nullptr;
        uint32_t textureCount = 0;
        /// SAMPLER 자리. 개수 0 이고 레이아웃의 샘플러 개수가 텍스처 개수와 같으면 텍스처마다 기본 샘플러를 씁니다.
        const Sampler* const* samplers = nullptr;
        uint32_t samplerCount = 0;
        /// STATIC_STORAGE 자리(dynamic = false 로 만든 버퍼). 레이아웃이 readonly 가 아니면 writable 버퍼여야 합니다.
        const StorageBuffer* const* storageBuffers = nullptr;
        uint32_t storageBufferCount = 0;
        /// DYNAMIC_STORAGE 자리(dynamic = true 로 만든 버퍼). 칸은 바인딩 때 고릅니다.
        const StorageBuffer* const* dynamicStorageBuffers = nullptr;
        uint32_t dynamicStorageBufferCount = 0;
        /// STORAGE_TEXTURE 자리(storage = true 로 만든 텍스처, 포맷은 셰이더의 포맷 한정자와 같아야 함). 타입은 셰이더 선언과 같아야 합니다
        /// (image2D = 2D, image2DArray = 2D 배열, image3D = 3D — 2D·배열이 다르면 MISMATCH, STORAGE_TEXTURE_TYPE).
        const Texture* const* storageTextures = nullptr;
        uint32_t storageTextureCount = 0;
        /// storageTextures 와 나란한 밉 번호(spec-04r G10). nullptr 이면 모두 0. 밉 수 이상이면 INVALID_ARGUMENT. 층은 늘 배열 통째입니다
        /// (셰이더의 image2DArray 가 층을 고름). 같은 텍스처의 서로 다른 밉을 한 세트의 두 자리에 묶을 수 있습니다(밉 사슬 — 앞 밉을
        /// 저장 자리로 읽고 imageLoad, 뒤 밉에 씀, 한 노드 안 디스패치 사이는 ComputePass::memoryBarrier). 같은 노드 안에서 한 밉을 샘플링
        /// 자리와 저장 자리로 함께 쓰지 마십시오(D3D12 하위 리소스 상태). 노드 끝에서 엔진은 텍스처 통째(모든 밉)를 읽기 상태로 넘깁니다.
        const uint32_t* storageTextureMips = nullptr;
        /// INPUT_ATTACHMENT 자리(셰이더의 YR_INPUT_ATTACHMENTS): 사슬 inputChain 의 서브패스 inputSubpass 가 읽는 색 첨부. 배열 칸 j 는 그 서브패스
        /// inputMask 의 j 번째 비트라, 레이아웃의 개수가 그 입력 수와 같아야 합니다(아니면 MISMATCH, INPUT_ATTACHMENTS). 이 세트는 그 서브패스의
        /// 그리기에만 씁니다. 백엔드마다 내용이 다릅니다(Vulkan 입력 첨부, 폴백은 첨부 텍스처, GLES framebuffer fetch 는 자리 없음).
        const RenderPassChain* inputChain = nullptr;
        uint32_t inputSubpass = 0;
        /// ACCELERATION_STRUCTURE 자리(TOP_LEVEL 가속 구조, 준고급 RAY_QUERY). 세트는 그 TLAS 의 참조를 쥡니다.
        const AccelerationStructure* const* accelerationStructures = nullptr;
        uint32_t accelerationStructureCount = 0;
    };

    /// 불변 세트. 갱신 API 가 없고, 바꾸려면 새로 만듭니다. 묶은 리소스의 참조를 쥡니다.
    class ShaderResourceSet : public detail::GfxHandle<ShaderResourceSet> {
        YR_GFX_HANDLE_BODY(ShaderResourceSet)
    };

    // =====================================================================
    // 가속 구조 (spec-09a RT2, 준고급 GfxFeature::RAY_QUERY)
    // =====================================================================
    //
    // 광선 질의(ray query)가 훑는 구조입니다. 두 층이고 핸들 하나(AccelerationStructure)가 종류 칸으로 가릅니다.
    //   BLAS  메시 하나의 삼각형(Graphics::createBottomLevel). 위치는 메시의 MeshCreationOptions::positionOffset·positionFormat 에서 읽습니다.
    //         고정 메시만 됩니다(모양이 바뀌지 않으므로 한 번 빌드하면 다시 빌드하지 않음).
    //   TLAS  BLAS 인스턴스들(Graphics::createTopLevel). 인스턴스는 CPU 가 update·updateRange 로 바꾸고, 바뀐 뒤의 첫 build 가 통째로 다시
    //         빌드합니다(바뀌지 않았으면 build 는 아무것도 하지 않음). 셰이더는 세트의 ACCELERATION_STRUCTURE 자리(TLAS)로 읽습니다.
    // 빌드: 컴퓨트 노드(ComputeGraph)의 기록 콜백에서 ComputePass::build 로 합니다(장치 빌드·직접 인자만, 스크래치는 엔진이 장치 정렬로 잡음).
    //       노드 하나에서 BLAS 들을 빌드하고 그것을 쓰는 TLAS 를 빌드하려면 그 사이에 ComputePass::memoryBarrier 를 부릅니다(디스패치와 같은
    //       위험 규칙 — 엔진은 짐작하지 않음). 노드 끝에서 빌드 결과를 뒤 노드의 셰이더 읽기에 넘기므로, 광선 노드는 빌드 노드를 선행으로 겁니다.
    // 수명: TLAS 는 인스턴스가 가리키는 BLAS 의 참조를 쥡니다. 인스턴스에서 빠진 BLAS 는 그 TLAS 를 쓴 제출이 끝난 뒤에 놓입니다.

    enum class AccelerationStructureKind : uint32_t {
        BOTTOM_LEVEL,
        TOP_LEVEL,
    };

    /// BLAS 하나(메시의 삼각형 범위).
    struct BottomLevelCreationOptions {
        /// 인덱스 메시면 인덱스 [first, first + count), 아니면 정점 [first, first + count) 를 삼각형 목록으로 읽습니다. count 0 이면 메시 전체
        /// (first 부터 끝까지). 삼각형 수가 0 이거나 3 의 배수가 아니면 INVALID_ARGUMENT.
        uint32_t first = 0;
        uint32_t count = 0;
        /// 모양이 바뀌는 메시(gpuWritable — 스키닝 출력, spec-58 AN4)의 BLAS. 켜면 갱신을 허용해(ALLOW_UPDATE·PREFER_FAST_BUILD) 만들고
        /// ComputePass::refit 으로 메시의 지금 내용에 맞춰 고칩니다(삼각형 차례·수는 그대로, 위치만 바뀜). 끄면 지금처럼 한 번만 빌드합니다.
        bool allowUpdate = false;
    };

    /// TLAS 하나.
    struct TopLevelCreationOptions {
        /// 빌드를 훑기 쪽으로 최적화(PREFER_FAST_TRACE)합니다. 기본은 빌드 쪽(PREFER_FAST_BUILD — 매 프레임 다시 빌드하는 TLAS).
        bool preferFastTrace = false;
    };

    /// TLAS 인스턴스 하나(AccelerationStructure::update 가 복사).
    struct AccelerationInstance {
        /// 지역 → 월드 3×4, 행 우선(transform[4r + c] = r 행 c 열). SceneInstanceRecord::world 와 같은 꼴입니다.
        float transform[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
        /// 셰이더가 읽는 사용자 번호(24비트, GLSL rayQueryGetIntersectionInstanceCustomIndexEXT·HLSL InstanceID()). 넘으면 update 가 false.
        uint32_t customIndex = 0;
        /// 광선 마스크(8비트). 0 이면 어떤 광선에도 맞지 않습니다.
        uint8_t mask = 0xFF;
        /// 이 인스턴스의 BLAS(BOTTOM_LEVEL, 필수). update 가 참조를 쥡니다.
        const AccelerationStructure* bottomLevel = nullptr;
    };

    /// 가속 구조. 삼각형은 늘 불투명(FORCE_OPAQUE)이고 앞뒤를 가리지 않습니다(컬링은 광선 깃발로).
    class AccelerationStructure : public detail::GfxHandle<AccelerationStructure> {
        YR_GFX_HANDLE_BODY(AccelerationStructure)
    public:
        AccelerationStructureKind kind() const;
        /// TLAS 의 인스턴스를 통째로 바꿉니다(count ≤ capacity). 다음 build 부터 반영합니다. BLAS·용량 초과·빈 BLAS·BLAS 가 아닌 것·옛
        /// 디바이스의 것·customIndex 가 24비트를 넘음은 false(아무것도 바꾸지 않음).
        bool update(const AccelerationInstance* instances, uint32_t count);
        /// TLAS 의 인스턴스 [first, first + count) 를 바꿉니다(지금 개수 안). 규칙은 update 와 같습니다.
        bool updateRange(const AccelerationInstance* instances, uint32_t first, uint32_t count);
        /// TLAS 의 용량과 지금 인스턴스 수. BLAS 는 0.
        uint32_t capacity() const;
        uint32_t instanceCount() const;
        /// 가속 구조 결과 버퍼의 바이트 수(측정용, 스크래치·인스턴스 버퍼는 뺌).
        uint64_t memorySize() const;
        /// 한 번이라도 빌드했는가(빌드를 기록한 노드를 냈는가).
        bool isBuilt() const;
    };

    // =====================================================================
    // 자원 표 (spec-34 IBc, 준고급 GfxFeature::TEXTURE_TABLE)
    // =====================================================================
    //
    // 2D 텍스처 칸 N 개의 표입니다. 셰이더는 #pragma yr_texture_table + YR_TEXTURE_TABLE(set, 0, name) 으로 세트 하나를 통째로 표에 주고
    // name[번호] 로 읽습니다(번호가 그리기 안에서 갈리면 nonuniformEXT(번호) — 쓰는 쪽이 붙임). 패스에는 RenderPass·ComputePass::bindTable 로 묶습니다.
    // 칸: add 가 빈 칸 번호를 내주고, replace 가 칸을 바꾸고, remove 가 칸을 비웁니다. 바뀐 내용은 다음 제출부터 보입니다(이미 기록한 그리기는
    // 그때의 내용을 봄 — 백엔드는 GPU 가 다 읽은 사본에 씀). 빈 칸은 엔진 기본 텍스처(1×1 검정 불투명)를 읽습니다.
    // 수명: 표는 칸 텍스처의 참조를 쥡니다. 바꾸거나 비운 칸의 옛 텍스처는 그때까지 표를 쓴 제출이 끝난 뒤 놓고, 비운 칸 번호도 그 뒤에야 add 가
    // 다시 내줍니다(GPU 가 아직 읽는 기록 번호가 새 텍스처를 가리키지 않게).
    // 텍스처는 샘플링할 수 있는 2D(배열·3D·큐브·다중 표본·정수 포맷이 아님)여야 합니다. 렌더 타깃의 colorTarget 도 됩니다.

    struct TextureTableCreationOptions {
        /// 칸 수(1 ~ GfxLimits::maxTextureTableSlots). 넘거나 0 이면 UNSUPPORTED·RESOURCE_LIMIT 또는 INVALID_ARGUMENT.
        uint32_t slotCount = 0;
    };

    /// 칸을 바꿀 수 있는 텍스처 표. 세트 불변 규칙의 유일한 예외입니다. tick 스레드에서만 바꿉니다.
    class TextureTable : public detail::GfxHandle<TextureTable> {
        YR_GFX_HANDLE_BODY(TextureTable)
    public:
        /// add 가 빈 칸이 없을 때 돌려주는 값.
        static constexpr uint32_t NO_SLOT = UINT32_MAX;
        uint32_t slotCount() const;
        /// 빈 칸 하나에 넣고 그 번호를 돌려줍니다. 빈 칸이 없거나(비운 칸이 아직 GPU 에 쓰이는 중 포함) 텍스처가 맞지 않으면 알리고 NO_SLOT.
        uint32_t add(const Texture& texture);
        /// add 로 받은(쓰는) 칸의 텍스처를 바꿉니다. 빈 칸·칸 수 밖이거나 텍스처가 맞지 않으면 알리고 무시.
        void replace(uint32_t slot, const Texture& texture);
        /// 칸을 비웁니다(기본 텍스처를 읽음). 이미 빈 칸이거나 칸 수 밖이면 알리고 무시.
        void remove(uint32_t slot);
    };

// YR_GFX_HANDLE_BODY 는 yr_gfx_pass.h(RenderPass)도 씁니다. 그 헤더 끝에서 지웁니다.

    // =====================================================================
    // 업로드 묶음
    // =====================================================================

    /// 살아 있는 동안 업로드 묶음을 엽니다(Graphics::beginUploadBatch / endUploadBatch 의 짝).
    ///
    ///     {
    ///         UploadBatch batch;
    ///         Mesh a = Graphics::createMesh(...);
    ///         Texture b = Graphics::createTexture(...);
    ///     }   // 여기서 둘의 전송을 한 번에 제출
    class UploadBatch {
    public:
        UploadBatch();
        ~UploadBatch();
        UploadBatch(const UploadBatch&) = delete;
        UploadBatch& operator=(const UploadBatch&) = delete;
    };
}

#endif
