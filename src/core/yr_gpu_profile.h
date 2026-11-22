#ifndef YR_GPU_PROFILE_H_
#define YR_GPU_PROFILE_H_

// GPU 측정(spec-29 GT). 엔진에는 고리(함수 표)만 있고, 재는 일은 측정 모듈 yr_gpuprofile(win DLL — 실행 파일 옆)이 합니다.
//   빌드 스위치  CMake YERM_GPU_PROFILE(AUTO = Debug 켬·Release 끔 | ON | OFF) → YR_GPU_PROFILE 1·0(yr_gfx.h). 끄면 고리·이름·구간이
//               모두 noop 이고 질의는 「없음」(GPU_PROFILE_BUILD_OFF)입니다.
//   모듈 올리기  스위치가 켜져 있으면 Context::startApp 이 그래픽스 초기화 **전에** 늘 올립니다(나중에 켜도 확장·기능이 있게).
//               못 찾거나 진입이 실패하면 「없음」(GPU_PROFILE_MODULE) — 앱은 그대로 돕니다.
//   켬/끔        기본 끔. Context::setGpuProfile(bool). 시작부터 켜려면 환경 변수 YR_GPU_PROFILE=1 이나 앱 start() 에서 setGpuProfile(true)
//               (모듈은 이미 올라 있으므로 처음 프레임부터 잼 — 사용자 2026-11-22).
//               끈 동안은 자국을 남기지 않습니다.
//   재는 단위    패스 그래프 노드마다 자동 앞뒤 자국(이름 = GfxGraph::setDebugName, 없으면 종류 자리표 "pass"·"present" 등) +
//               앱 구간 GpuScope(기록 중인 RenderPass 안). 이름이 같은 것은 한 줄로 묶습니다.
//   읽기         프레임 슬롯 링으로 몇 프레임 늦게(멈추지 않음). 값은 최근 1 초 창 평균 + 마지막 값(ms).
//   백엔드       Vulkan·D3D11·D3D12·GL(win), Vulkan·GLES(android), WebGL·WebGPU(웹 — 모듈 정적 연결). 못 하면 「없음」 + 까닭.
//   디버그 이름  핸들 setDebugName·노드 이름 → 원래 핸들 이름·패스 표시(③), Context::gpuDebugNames 가 못 하는 까닭.
//   보이기       GpuProfileParams — 결과를 Debug Parameter 표(묶음 하나)에 내고 「측정」 체크로 켬/끔(④a).
//   비교 판      평소 값은 그대로 두고, 백엔드·조건끼리 꼭 맞대야 할 때만(사용자 2026-11-22 — D3D11 시각 질의가 앞서 낸 일을 기다리지 않아
//               노드 값이 가끔 크게 어긋남): Context::setGpuProfileCompare(FRAME | NODES) 또는 환경 변수 YR_GPU_PROFILE_COMPARE=1|2.
//               FRAME 은 프레임 첫 노드 앞·present 노드 앞(없으면 프레임 끝)에서 GPU 를 비우고 그 사이를 "frame" 줄로, NODES 는 노드
//               앞마다도 비워 노드 줄이 실행과 맞게. 뒤 비움 직전에 클럭을 읽어 gpuClockMHz·memoryClockMHz(win NVIDIA). 켠 동안의
//               CPU 프레임 시간은 GPU 를 기다린 몫이 섞이니 쓰지 마십시오.

#include "yr_gfx.h"
#include "yr_gfx_pass.h"
#include "yr_gpu_profile_abi.h"

namespace yr {

    /// Context::gpuProfile() 의 결과. reason 이 NONE 이 아니면 측정 「없음」이고 그 까닭입니다(entries 는 비어 있음).
    /// 비교 판(위 머리 주석). 기본 OFF.
    enum class GpuProfileCompare : uint8_t { OFF, FRAME, NODES };

    struct GpuProfile {
        GfxReason reason = GfxReason::NONE;
        /// 타일 GPU 라 패스별 시간이 덜 정확함 — 값은 「타일 — 참고」로 봅니다.
        bool tiled = false;
        /// 비교 판의 최근 1 초 창 클럭 평균(MHz, 뒤 비움 직전에 읽음). 못 주면 0 이고 clockReason 이 까닭(GPU_PROFILE_CLOCK).
        float gpuClockMHz = 0;
        float memoryClockMHz = 0;
        GfxReason clockReason = GfxReason::NONE;
        Array<GpuProfileEntry> entries;
    };

    /// 앱 구간. 수명 동안 기록 중인 패스에 앞뒤 자국을 남깁니다(RenderPass::beginGpuScope·endGpuScope 와 같음). 이름은 그대로 들고 있지
    /// 않고 바로 넘깁니다. 빌드 스위치가 꺼지면 아무것도 하지 않습니다.
    class GpuScope {
    public:
        GpuScope(RenderPass& pass, const char* name) : pass(pass) { pass.beginGpuScope(name); }
        ~GpuScope() { pass.endGpuScope(); }
        GpuScope(const GpuScope&) = delete;
        GpuScope& operator=(const GpuScope&) = delete;
    private:
        RenderPass& pass;
    };

    /// 측정 결과를 Debug Parameter 표에 냅니다(spec-29 GT ④a). 앱이 멤버로 두고 update() 를 프레임마다(tick) 부릅니다. 묶음 group 아래:
    ///   측정   체크(UiCheck) — 바꾸면 Context::setGpuProfile(처음 값은 지금 상태 — 환경 변수 YR_GPU_PROFILE=1 이면 켜짐)
    ///   상태   글 — "켬"·"켬 — 타일, 참고"·"없음 (까닭 N)"
    ///   합계   글 — 노드 줄 평균의 합(ms)
    ///   노드/<이름>   글 — "1.23 ms (last 1.20)", 큰 순(구간 이름의 '/' 는 '|' 로 — 경로 성분 안에 못 들어감)
    /// 글 칸은 잠가 둡니다(보기만). 1 초마다 갱신하고, 사라진 노드의 칸은 내립니다. 버리면 묶음의 칸을 모두 내립니다.
    /// 빌드 스위치 YR_GPU_PROFILE 이나 YR_DEBUG_PARAM 이 꺼지면 아무것도 하지 않습니다.
    class GpuProfileParams {
    public:
        explicit GpuProfileParams(StringView group = "GPU");
        ~GpuProfileParams();
        GpuProfileParams(const GpuProfileParams&) = delete;
        GpuProfileParams& operator=(const GpuProfileParams&) = delete;
        void update();
    private:
        String group;
        Array<String> shown;       // 지금 표에 있는 노드 칸 경로
        int64_t lastNs = INT64_MIN;
    };

    namespace detail {
#if YR_GPU_PROFILE
        const GpuProfileHooks* gpuProfileHooks() noexcept;
        /// 모듈이 올라 있고 측정이 켜졌음(백엔드가 재지 못하는 노드를 한 번 알릴 때 씀 — WebGPU 전송 노드).
        bool gpuProfileEnabled() noexcept;

        /// 패스 표시(spec-29 GT ③ — 디버거 캡처의 구간): 노드 이름, 없으면 종류 자리표. 측정 켬/끔과 무관하게 모듈이 있으면 늘.
        inline const char* gpuProfileKindLabel(GpuProfileKind kind) noexcept {
            switch(kind) {
                case GpuProfileKind::PASS: return "pass";
                case GpuProfileKind::SUBPASS: return "subpass";
                case GpuProfileKind::PRESENT: return "present";
                case GpuProfileKind::COMPUTE: return "compute";
                case GpuProfileKind::TRANSFER: return "transfer";
            }
            return "node";
        }
        inline void gpuProfileLabelBegin(void* cmd, const char* name, GpuProfileKind kind) {
            const GpuProfileHooks* gp = gpuProfileHooks();
            if(cmd && gp && gp->labelBegin) gp->labelBegin(cmd, name && name[0] ? name : gpuProfileKindLabel(kind));
        }
        inline void gpuProfileLabelEnd(void* cmd) {
            const GpuProfileHooks* gp = gpuProfileHooks();
            if(cmd && gp && gp->labelEnd) gp->labelEnd(cmd);
        }

        /// 즉시 기록 백엔드(D3D11·GL·GLES)의 노드 자국: 수명 동안이 노드(앞 자국·통계 열기·패스 표시 → 소멸할 때 표시 닫기·통계 닫기·뒤 자국).
        /// cmd 는 그 백엔드가 모듈에 넘기는 값(D3D11 즉시 컨텍스트, GL GPU_PROFILE_IMMEDIATE — 널이면 재지도 표시하지도 않음). 측정이 꺼졌으면
        /// 자국은 없고 표시만(모듈이 있으면).
        class GpuProfileNodeMark {
        public:
            GpuProfileNodeMark(void* cmd, GpuProfileKind kind, const char* name) : cmd(cmd) {
                const GpuProfileHooks* gp = gpuProfileHooks();
                hooks = cmd && gp && gp->open && gp->stamp ? gp : nullptr;   // cmd 널 = 이 노드는 재지 않음
                node = hooks ? hooks->open(cmd, kind, name) : GPU_PROFILE_NONE;
                if(node != GPU_PROFILE_NONE) hooks->stamp(cmd, node, false);
                labeled = cmd && gp && gp->labelBegin;
                if(labeled) gpuProfileLabelBegin(cmd, name, kind);
            }
            ~GpuProfileNodeMark() { end(); }
            /// 표시를 닫고 뒤 자국을 지금(소멸 전에 노드를 끝냄 — 노드 끝의 디버그 오류 확인처럼 GPU 일이 아닌 것을 빼려고). 두 번째부터는
            /// 아무것도 안 함.
            void end() {
                if(labeled) gpuProfileLabelEnd(cmd);
                labeled = false;
                if(node != GPU_PROFILE_NONE) hooks->stamp(cmd, node, true);
                node = GPU_PROFILE_NONE;
            }
            GpuProfileNodeMark(const GpuProfileNodeMark&) = delete;
            GpuProfileNodeMark& operator=(const GpuProfileNodeMark&) = delete;
            uint32_t id() const noexcept { return node; }
        private:
            const GpuProfileHooks* hooks;
            void* cmd;
            uint32_t node;
            bool labeled = false;
        };

        /// 패스 기록 중 열린 구간(백엔드의 패스 객체가 들고, RenderPass::beginGpuScope·endGpuScope 가 씀). 노드가 기록 전에 node 를 넣음.
        struct GpuProfileScopes {
            static constexpr uint32_t MAX_DEPTH = 8;
            uint32_t node = GPU_PROFILE_NONE;
            uint32_t scopes[MAX_DEPTH]{};
            uint32_t depth = 0;
            void start(uint32_t n) noexcept { node = n; depth = 0; }
            void begin(void* cmd, const char* name) {
                const GpuProfileHooks* gp = gpuProfileHooks();
                const uint32_t s = gp && gp->scopeBegin && node != GPU_PROFILE_NONE ? gp->scopeBegin(cmd, node, name) : GPU_PROFILE_NONE;
                if(depth < MAX_DEPTH) scopes[depth] = s;
                ++depth;   // 넘친 구간도 세어 짝을 맞춤(자국은 없음)
            }
            void end(void* cmd) {
                if(depth == 0) return;
                --depth;
                if(depth >= MAX_DEPTH) return;
                const GpuProfileHooks* gp = gpuProfileHooks();
                if(gp && gp->scopeEnd && scopes[depth] != GPU_PROFILE_NONE) gp->scopeEnd(cmd, node, scopes[depth]);
            }
        };

        // gpuProfileHooks: 모듈의 함수 표(올리지 못했으면 nullptr). 백엔드가 고리를 부를 때 씀(위에 선언).
        /// 모듈 올리기·내리기(Context 가 그래픽스 초기화 앞·해제 뒤에 부름). 올릴 때 환경 변수 YR_GPU_PROFILE=1 이면 켬.
        void loadGpuProfileModule();
        void unloadGpuProfileModule();
        /// 백엔드: 장치를 만든 직후·없애기 직전(host 의 백엔드 칸을 채워 넘김).
        void gpuProfileDeviceCreated(GpuProfileHost& host);
        void gpuProfileDeviceDestroying();
        /// Context::tick 이 프레임마다.
        void gpuProfileFrameEnd();
#else
        inline const GpuProfileHooks* gpuProfileHooks() noexcept { return nullptr; }
        inline bool gpuProfileEnabled() noexcept { return false; }
        inline void loadGpuProfileModule() {}
        inline void unloadGpuProfileModule() {}
        inline void gpuProfileDeviceCreated(GpuProfileHost&) {}
        inline void gpuProfileDeviceDestroying() {}
        inline void gpuProfileFrameEnd() {}
#endif
    }
}

#endif // YR_GPU_PROFILE_H_
