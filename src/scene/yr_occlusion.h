#ifndef YR_OCCLUSION_H_
#define YR_OCCLUSION_H_

// CPU 소프트웨어 가림: 가리개를 작은 깊이 버퍼에 그리고, 경계 상자·구가 그 뒤에 완전히 가렸는지 시험합니다.
// 씬에 묶이지 않는 부품입니다(보기가 쓰는 길은 yr_scene.h).
//
//   규약    깊이는 엔진 NDC 의 역 Z 입니다(near 1, far 0). 행렬은 STANDARD 규약의 viewProj(cmat4, clip = M · 점) 하나이고,
//           패스의 규약·화면 회전과 상관없습니다. 버퍼는 NDC [-1, 1]² 를 덮고, 0 행이 위(v = +1)입니다.
//           픽셀 (i, j) 는 픽셀 공간 [i, i+1] × [j, j+1] 이고, u = 2x / 너비 − 1, v = 1 − 2y / 높이 입니다.
//           지운 값은 0(far)이고 칸마다 큰 값(가까운 것)이 남습니다.
//   보수성  계약은 "보이는 것을 가렸다고 하지 않음"입니다. 칸 값은 그 픽셀 넓이 전체에서 가리개 겉면 깊이의 하한입니다.
//           - 가리개는 픽셀 넓이 전체가 덮일 때만 쓰고(네 귀퉁이 기준), 그 넓이에서 가장 먼 깊이를 씁니다.
//           - 시험은 화면 사각형을 바깥으로 둥글리고, 도형의 가장 가까운 깊이가 덮인 모든 칸보다 엄격히 멀 때만 가렸다고 합니다.
//           - near 면 앞(카메라 쪽)으로 들어오는 가리개 부분은 쓰지 않습니다(GPU 가 잘라 속이 보이므로). 시험 도형이 near 면이나
//             카메라 면에 걸치면 보이는 것으로 봅니다.
//           - 부동소수 오차는 쓰는 쪽은 안으로·멀게, 시험 쪽은 바깥으로·가깝게 여유를 둡니다.
//   가리개  볼록 도형을 통째로 그립니다(삼각형으로 나누지 않으므로 이음매 구멍이 없음). 모두 닫힌 도형의 겉면이고 양쪽에서 가립니다.
//           - 상자: 중심 ± 반 축 셋(평행육면체 — 회전·스케일·전단을 받은 상자). 축은 일차 독립이어야 합니다.
//           - 사각형: 중심 ± 반 축 둘(평행사변형, 두께 없는 벽).
//           - 구: 상수 깊이 타원. 깊이는 구를 담는 등깊이 면 중 가장 먼 것이라 중심보다 멉니다(화면 가장자리에서도 보수적).
//             near 면이나 카메라 면에 걸치는 구는 그리지 않습니다.
//           퇴화(축이 일차 종속·길이 0)하거나 카메라가 겉면 평면 위에 있으면 그리지 않습니다(0 을 돌려줌, 보수적).
//   행렬    setViewProj 가 성공하기 전이나 실패한 뒤에는 그리기가 아무것도 하지 않고 시험은 늘 보임입니다.
//   판      SSE2·NEON·스칼라(yr_simd_ops.h)이고, 같은 입력이면 판끼리 결과가 비트까지 같습니다(곱셈·덧셈을 합치지 않음).
//   입력    NaN·무한은 디버그에서 YR_DEBUG_ALERT 후 그리지 않거나(0) 보임이고, 릴리스는 검사하지 않습니다.
//   스레드  한 객체를 동시에 쓰지 않으면 어느 스레드에서나 됩니다. 시험(const)끼리는 동시에 불러도 됩니다.
//
//     OcclusionBuffer ob;
//     ob.resize(320, 180);
//     ob.setViewProj(viewProj);              // 지웁니다
//     ob.drawBox(c, ax, ay, az);
//     if (!ob.testAABB(center, extent)) { /* 가렸음 */ }

#include "../math/yr_math.h"

#include <cstdint>

namespace yr {

    class OcclusionBuffer {
    public:
        /// 한 변의 상한.
        static constexpr uint32_t MAX_SIZE = 4096;

        OcclusionBuffer() = default;
        ~OcclusionBuffer();
        OcclusionBuffer(const OcclusionBuffer&) = delete;
        OcclusionBuffer& operator=(const OcclusionBuffer&) = delete;

        /// 크기를 바꾸고 지웁니다. 0 이거나 MAX_SIZE 를 넘으면 YR_DEBUG_ALERT 후 false(그대로).
        bool resize(uint32_t width, uint32_t height);
        uint32_t width() const noexcept { return w; }
        uint32_t height() const noexcept { return h; }
        /// 한 행의 칸 수(너비를 4 의 배수로 올림). 너비 밖 칸의 값은 정하지 않습니다.
        uint32_t pitch() const noexcept { return stride; }
        /// 칸 값(행 우선, 0 행이 위). 크기가 없으면 nullptr. 16바이트 정렬.
        const float* data() const noexcept { return depth; }

        /// 시점을 정하고 지웁니다. 역행렬이 없거나 유한하지 않으면(디버그 알림) false 이고 그 뒤 그리기·시험은 위 "행렬"대로입니다.
        bool setViewProj(const cmat4& viewProj);
        /// 모든 칸을 0(far)으로.
        void clear();

        /// 상자(중심 ± 반 축 셋, 구성품 xyz)를 그리고 덮은 픽셀 수를 돌려줍니다(값이 이미 더 가까웠던 칸도 셈).
        uint32_t drawBox(const vec4& center, const vec4& axisX, const vec4& axisY, const vec4& axisZ);
        /// 사각형(중심 ± 반 축 둘)을 그립니다. 돌려주는 값은 drawBox 와 같습니다.
        uint32_t drawQuad(const vec4& center, const vec4& axisX, const vec4& axisY);
        /// 구를 그립니다. 돌려주는 값은 drawBox 와 같습니다.
        uint32_t drawSphere(const vec4& center, float radius);

        /// 축 정렬 상자(중심 ± 반 크기)가 보일 수 있으면 true, 다 가렸으면 false.
        bool testAABB(const vec4& center, const vec4& extent) const;
        /// 구가 보일 수 있으면 true(구를 담는 축 정렬 상자로 시험).
        bool testSphere(const vec4& center, float radius) const;
        /// indices[0..n) 번째 상자(성분별 배열 cx..ez 의 그 번호)를 시험해 보일 수 있는 번호만 순서대로 out 에 채우고 개수를 돌려줍니다.
        /// out 은 indices 와 같은 자리여도 됩니다(제자리). 배열 정렬은 필요 없습니다.
        uint32_t testAABBs(const float* cx, const float* cy, const float* cz, const float* ex, const float* ey, const float* ez,
                           const uint32_t* indices, uint32_t n, uint32_t* out) const;
        /// testAABBs 의 구 판(중심 cx·cy·cz, 반지름 r).
        uint32_t testSpheres(const float* cx, const float* cy, const float* cz, const float* r,
                             const uint32_t* indices, uint32_t n, uint32_t* out) const;

    private:
        float* depth = nullptr;
        /// 구의 귀퉁이 행 둘(stride + 8 칸씩).
        float* corners = nullptr;
        uint32_t w = 0, h = 0, stride = 0;
        bool ready = false;
        /// viewProj(float, 시험용)와 그 역(double, 그리기 준비용). 열 우선.
        float m[16] = {};
        double mInv[16] = {};
    };
}

#endif // YR_OCCLUSION_H_
