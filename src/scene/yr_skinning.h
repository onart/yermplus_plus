#ifndef YR_SKINNING_H_
#define YR_SKINNING_H_

// 스키닝(spec-58 AN4, STRUCTURE 노드 SKINNING): 스킨 원본 메시를 관절 행렬로 옮긴 출력 메시를 컴퓨트로 짓는 노드입니다(컴퓨트 프리스킨).
// 한 번 스킨한 출력 메시를 그림자·깊이·주 패스와 광선 BLAS 가 함께 씁니다.
//
//   윗단이 씬마다(또는 앱에 하나) Skinning 하나를 두고, 출력 메시를 그리는 패스 노드들과 SceneAccelBuilder 의 선행으로 겁니다(SceneAccelBuilder
//   와 같은 꼴 — 엔진이 알아서 만들지 않음). 원본마다 add 로 일감을 만들고 출력 메시를 항목의 기하에 넣은 뒤, 프레임마다 setPalette 로
//   관절 행렬을 올립니다. 노드가 돌면 일감마다 디스패치 하나이고, 노드 끝 장벽이 출력을 뒤 노드의 정점·인덱스 입력에 보이게 합니다.
//
//   원본 꼴: 앞 48 바이트가 Lit FLOAT 꼴(위치 F32x3 0 · 법선 F32x3 12 · uv F32x2 24 · 접선 F32x4 32)이고 그 뒤 JOINTS0(U16x4, 48)·
//   WEIGHTS0(정규화 U16x4, 56), 보폭 64 — bakeGltf 가 스킨 메시를 이 꼴로 굽습니다(기술 꼴 + 관절·가중치). 다른 꼴은 add 가 거절합니다.
//   원본 메시는 gpuWritable 이어야 합니다(MeshAsset::createMesh 가 컴퓨트가 있으면 관절이 있는 꼴을 그렇게 올림).
//   출력: Lit FLOAT 꼴 48 바이트 gpuWritable 메시, 인덱스는 원본과 같은 값·같은 차례(첫 디스패치가 옮김)라 부분 범위(first·count)를 그대로 씀.
//   관절 행렬: 관절마다 3×4 행 우선(float 12) — 메시 노드 지역 좌표의 점을 옮긴 메시 노드 지역 좌표로(그 노드의 모델 행렬의 역 · 관절 모델
//   행렬 · 역바인드). 가중치는 합으로 나누고(합 0 이면 관절 0), 법선·접선은 3×3 으로 옮겨 정규화합니다(균일하지 않은 배율의 역전치는 아님).
//
// 컴퓨트가 없는 백엔드(GLES 3.0·WebGL 2)에서는 supported() 가 false 이고 add 가 거절합니다 — 그쪽은 정점 셰이더 스키닝(대체 길)입니다.
// tick 스레드 전용(그래픽스 리소스 생성·갱신).

#include "../core/yr_array.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"

#include <cstdint>

namespace yr {

    /// 스킨 원본의 보폭·출력 보폭(바이트).
    constexpr uint32_t SKIN_SOURCE_STRIDE = 64;
    constexpr uint32_t SKIN_OUTPUT_STRIDE = 48;

    class Skinning final : public ComputeGraph, ComputeRecorder {
    public:
        static constexpr uint32_t NONE = UINT32_MAX;

        Skinning();
        ~Skinning() override;
        Skinning(const Skinning&) = delete;
        Skinning& operator=(const Skinning&) = delete;

        /// 이 백엔드에서 컴퓨트 스키닝을 할 수 있는가(COMPUTE·STORAGE_BUFFER).
        static bool supported();

        /// 원본 메시(gpuWritable, 위 원본 꼴)의 정점 vertexCount 개·인덱스 indexCount 개(크기 indexSize)를 관절 jointCount 개로 스킨하는 일감.
        /// 출력 메시를 만들고 번호를 돌려줍니다. 실패(컴퓨트 없음·꼴이 다름·생성 실패)는 알리고 NONE. 관절 행렬은 처음에 모두 항등.
        uint32_t add(const Mesh& source, uint32_t vertexCount, uint32_t vertexStride, uint32_t indexCount, uint32_t indexSize, uint32_t jointCount);
        /// 일감의 출력 메시(번호가 없으면 빈 핸들).
        const Mesh& output(uint32_t job) const noexcept;
        /// 관절 행렬을 올립니다(count 는 add 의 jointCount, 관절마다 float 12). 다음 노드 실행부터 보입니다. 번호·개수가 맞지 않으면 false.
        bool setPalette(uint32_t job, const float* matrices, uint32_t count);
        /// 일감을 놓습니다(출력 메시는 그것을 든 항목이 놓을 때 풀림). 번호는 다시 쓰입니다.
        void remove(uint32_t job);
        /// 살아 있는 일감 수.
        uint32_t jobCount() const noexcept { return live; }

    private:
        void record(ComputePass& pass) override;
        bool createPipeline();

        struct Job {
            Mesh source;
            Mesh output;
            StorageBuffer palette;
            ShaderResourceSet sourceSet, outputSet, paletteSet;
            uint32_t vertexCount = 0;
            uint32_t sourceWords = 0;        // 원본 보폭(단어)
            uint32_t indexWords = 0;         // 인덱스 영역 단어 수
            uint32_t sourceIndexWord = 0, outputIndexWord = 0;
            uint32_t jointCount = 0;
            bool indicesCopied = false;      // 디바이스를 되살리면 다시 옮김
            bool used = false;
        };
        Array<Job> jobs;
        Array<uint32_t> freeJobs;
        uint32_t live = 0;
        uint32_t restores = 0;   // 지난 실행 때의 detail::deviceRestoreCount
        ShaderModule shader;
        ComputePipeline pipeline;
        bool pipelineTried = false;
    };
}

#endif
