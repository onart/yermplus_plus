#ifndef YR_TENSOR_H_
#define YR_TENSOR_H_

// float 텐서(spec-13 A1, 단일 스레드 판).
//
// - 원소는 float 만, 연속 저장만입니다. 모양은 차원 크기 배열 + 차원 수(1 ~ TENSOR_MAX_DIMS)입니다.
//   차원 수 0 은 빈 텐서(원소 0 개)이고, 어느 차원이 0 이어도 원소 0 개입니다.
// - Tensor 는 배열을 소유합니다(64 바이트 정렬, 할당은 64 바이트 단위로 올림). TensorView·TensorMutView 는 남의 배열
//   (std::vector<float>·vec4[]·오디오 버퍼·다른 Tensor)을 모양과 함께 가리키기만 하며, **가리키는 배열의 수명은 윗단이
//   보장합니다**. 모든 연산은 뷰를 받고, Tensor 는 두 뷰로 암묵 변환됩니다. 뷰는 정렬을 요구하지 않습니다.
// - 연산은 즉시 계산이고 결과를 out(미리 모양을 맞춘 가변 뷰)에 씁니다. 연산 안에서 할당하지 않습니다.
//   out 모양이 결과 모양과 다르면 디버그에서 YR_DEBUG_ALERT 를 내고 out 을 건드리지 않고 돌아갑니다.
//   out 이 입력과 **완전히 같은 곳**(같은 시작 주소)이면 됩니다(제자리). 일부만 겹치면 결과가 정의되지 않으며,
//   디버그 빌드에서 알리고 돌아갑니다.
// - 브로드캐스팅은 스칼라와 같은 모양끼리만입니다.
// - 편의 연산자(a + b 등)만 새 Tensor 를 돌려주며 **할당이 있습니다**. 복합 대입(+= 등)은 제자리라 할당이 없습니다.
// - 긴 배열 커널은 Context::hardware.simd 로 단계를 고릅니다(스칼라·SSE2·AVX2+FMA·NEON). 같은 단계 안에서는 같은 입력에
//   늘 같은 비트를 내지만, 단계 사이에는 끝자리가 다를 수 있습니다(FMA 단계의 fma·axpy·lerp, 리덕션의 합산 순서).
// - 리덕션은 앞에서부터 4096 원소 덩어리의 부분 결과를 정해진 순서로 합칩니다(TENSOR_REDUCE_CHUNK).
// - NaN 이 섞인 입력의 minimum·maximum·max·min 결과와 ±0 의 부호는 단계마다 다를 수 있습니다.
//
// 이 헤더는 단계별 cpp(yr_tensor_avx2.cpp)도 포함합니다. 그 파일은 이 헤더의 inline 함수를 쓰지 않아야 합니다
// (그 단계 플래그로 컴파일된 사본이 링크에서 대표로 뽑혀 낮은 단계 CPU 에서 죽을 수 있음).

#include <cstddef>
#include <cstdint>
#include <initializer_list>

namespace yr {

    /// 최대 차원 수. 모양 배열의 크기일 뿐이며 저장 형식·ABI 에 드러나지 않습니다.
    constexpr uint32_t TENSOR_MAX_DIMS = 4;
    /// 리덕션 덩어리 크기(원소). 부분 결과를 이 단위로 만들고 앞에서부터 차례로 합칩니다.
    constexpr size_t TENSOR_REDUCE_CHUNK = 4096;

    /// 병렬 문턱의 연산 갈래(yr_tensor_pool.cpp). 일의 양은 ELEMENTWISE·REDUCE 는 원소 수, MATMUL 은 배치 × M × N × K 입니다.
    enum class TensorWork : uint8_t { ELEMENTWISE, REDUCE, MATMUL };

    class TensorMutView;

    /// 읽기 전용 비소유 뷰: float 포인터 + 모양.
    class TensorView {
    public:
        TensorView() = default;
        /// 차원이 0 개이거나 TENSOR_MAX_DIMS 를 넘으면 알리고 빈 뷰가 됩니다.
        TensorView(const float* data, std::initializer_list<size_t> shape);
        TensorView(const float* data, const size_t* shape, uint32_t ndim);

        const float* data() const { return data_; }
        uint32_t ndim() const { return ndim_; }
        /// i 번째 차원 크기. i >= ndim() 이면 1 입니다.
        size_t dim(uint32_t i) const { return i < ndim_ ? dims_[i] : 1; }
        /// 차원 크기 배열(앞 ndim() 개가 유효).
        const size_t* dims() const { return dims_; }
        /// 원소 수(모든 차원의 곱, 차원 수 0 이면 0).
        size_t count() const;
        /// 차원 수와 각 차원 크기가 같은지.
        bool sameShape(const TensorView& other) const;
        /// [p, p + n) 와 겹치되 시작 주소가 다른지(일부 겹침). 같은 시작 주소는 제자리로 봅니다.
        bool overlapsPartly(const float* p, size_t n) const;

    private:
        friend class TensorMutView;
        friend class Tensor;
        const float* data_ = nullptr;
        size_t dims_[TENSOR_MAX_DIMS] = {};
        uint32_t ndim_ = 0;
    };

    /// 쓰기 가능한 비소유 뷰. 연산의 out 칸입니다. TensorView 로 암묵 변환됩니다.
    class TensorMutView {
    public:
        TensorMutView() = default;
        TensorMutView(float* data, std::initializer_list<size_t> shape);
        TensorMutView(float* data, const size_t* shape, uint32_t ndim);

        float* data() const { return const_cast<float*>(view_.data_); }
        uint32_t ndim() const { return view_.ndim_; }
        size_t dim(uint32_t i) const { return view_.dim(i); }
        size_t count() const { return view_.count(); }
        operator TensorView() const { return view_; }

    private:
        TensorView view_;
    };

    /// 소유 텐서: 머리(모양·포인터·용량) + 따로 할당한 64 바이트 정렬 배열. 원소 값은 처음에 정해져 있지 않습니다.
    class Tensor {
    public:
        Tensor() = default;
        /// 모양대로 할당합니다(값은 초기화하지 않음).
        explicit Tensor(std::initializer_list<size_t> shape);
        Tensor(const size_t* shape, uint32_t ndim);
        /// 깊은 복사(할당 있음). 대입은 용량이 모자랄 때만 다시 할당합니다.
        Tensor(const Tensor& other);
        Tensor& operator=(const Tensor& other);
        Tensor(Tensor&& other) noexcept;
        Tensor& operator=(Tensor&& other) noexcept;
        ~Tensor();

        float* data() { return const_cast<float*>(view_.data_); }
        const float* data() const { return view_.data_; }
        uint32_t ndim() const { return view_.ndim_; }
        size_t dim(uint32_t i) const { return view_.dim(i); }
        size_t count() const { return view_.count(); }
        /// 할당된 원소 수.
        size_t capacity() const { return capacity_; }

        /// 모양만 바꿉니다(원소 수가 같아야 함, 할당 없음, 값 그대로). 원소 수가 다르면 알리고 그대로 둡니다.
        void reshape(std::initializer_list<size_t> shape);
        void reshape(const size_t* shape, uint32_t ndim);
        /// 모양을 바꾸고, 용량이 모자라면 다시 할당합니다(줄이지 않음). **std::vector 와 달리 값을 보존하지 않습니다.**
        void resize(std::initializer_list<size_t> shape);
        void resize(const size_t* shape, uint32_t ndim);

        operator TensorView() const { return view_; }
        operator TensorMutView() { return TensorMutView(data(), view_.dims_, view_.ndim_); }

        /// 제자리 원소별 연산(할당 없음). 모양이 다르면 알리고 그대로 둡니다.
        Tensor& operator+=(TensorView b);
        Tensor& operator-=(TensorView b);
        Tensor& operator*=(TensorView b);
        Tensor& operator/=(TensorView b);
        Tensor& operator+=(float s);
        Tensor& operator-=(float s);
        Tensor& operator*=(float s);
        Tensor& operator/=(float s);

    private:
        TensorView view_;
        size_t capacity_ = 0;
    };

    // 편의 연산자. 결과 모양의 새 Tensor 를 할당해 돌려줍니다. 모양이 다르면 알리고 빈 Tensor 를 돌려줍니다.
    Tensor operator+(TensorView a, TensorView b);
    Tensor operator-(TensorView a, TensorView b);
    Tensor operator*(TensorView a, TensorView b);
    Tensor operator/(TensorView a, TensorView b);
    Tensor operator+(TensorView a, float s);
    Tensor operator-(TensorView a, float s);
    Tensor operator*(TensorView a, float s);
    Tensor operator/(TensorView a, float s);
    Tensor operator+(float s, TensorView a);
    Tensor operator-(float s, TensorView a);
    Tensor operator*(float s, TensorView a);
    Tensor operator/(float s, TensorView a);

    namespace tensor {

        // ---------------------------------------------------------------- 원소별 (out 은 입력과 같은 모양)
        /// out = a + b
        void add(TensorMutView out, TensorView a, TensorView b);
        /// out = a - b
        void sub(TensorMutView out, TensorView a, TensorView b);
        /// out = a * b
        void mul(TensorMutView out, TensorView a, TensorView b);
        /// out = a / b
        void div(TensorMutView out, TensorView a, TensorView b);
        /// out = a < b ? a : b
        void minimum(TensorMutView out, TensorView a, TensorView b);
        /// out = a > b ? a : b
        void maximum(TensorMutView out, TensorView a, TensorView b);

        /// out = a + s
        void add(TensorMutView out, TensorView a, float s);
        /// out = a - s
        void sub(TensorMutView out, TensorView a, float s);
        /// out = s - a
        void sub(TensorMutView out, float s, TensorView a);
        /// out = a * s
        void mul(TensorMutView out, TensorView a, float s);
        /// out = a / s (역수 곱이 아니라 나눗셈)
        void div(TensorMutView out, TensorView a, float s);
        /// out = s / a
        void div(TensorMutView out, float s, TensorView a);

        /// out = a * b + c. 스칼라·SSE2 단계는 곱한 뒤 더하고(반올림 두 번), AVX2·NEON 은 FMA(한 번)입니다.
        void fma(TensorMutView out, TensorView a, TensorView b, TensorView c);
        /// out = alpha * x + y. 반올림은 fma 와 같습니다.
        void axpy(TensorMutView out, float alpha, TensorView x, TensorView y);
        /// out = a + t * (b - a). 반올림은 fma 와 같습니다(뺄셈 뒤 곱·더하기).
        void lerp(TensorMutView out, TensorView a, TensorView b, float t);

        // ---------------------------------------------------------------- 전체 리덕션
        /// 모든 원소의 합. 빈 텐서는 0.
        float sum(TensorView a);
        /// 가장 큰 원소. 빈 텐서는 알리고 NaN.
        float max(TensorView a);
        /// 가장 작은 원소. 빈 텐서는 알리고 NaN.
        float min(TensorView a);
        /// 같은 모양 두 텐서의 원소별 곱의 합. 빈 텐서는 0, 모양이 다르면 알리고 0.
        float dot(TensorView a, TensorView b);

        // ---------------------------------------------------------------- 축 리덕션
        // 축 하나(0 <= axis < a.ndim())를 줄입니다. out 은 a 와 차원 수가 같고 줄인 축의 크기만 1 입니다(keepdims).
        // 여러 축은 차례로 부르십시오. 축 크기가 0 이면 sum 은 0, mean 은 NaN, max·min 은 알리고 NaN 입니다.
        void sumAxis(TensorMutView out, TensorView a, uint32_t axis);
        void maxAxis(TensorMutView out, TensorView a, uint32_t axis);
        void minAxis(TensorMutView out, TensorView a, uint32_t axis);
        /// 합을 축 크기로 나눔(나눗셈).
        void meanAxis(TensorMutView out, TensorView a, uint32_t axis);

        // ---------------------------------------------------------------- 행렬 곱(yr_tensor_matmul.cpp)
        /// out = a · b. a 는 {…, M, K}(transA 면 {…, K, M}), b 는 {…, K, N}(transB 면 {…, N, K}), out 은 {…, M, N}.
        /// 세 텐서는 차원 수(2 이상)와 앞 차원(배치)이 같아야 합니다(브로드캐스팅 없음). 모양이 다르면 알리고 out 을 건드리지 않습니다.
        /// out 은 a·b 와 조금도 겹치면 안 됩니다(디버그에서 알림). K 가 0 이면 out 은 0 입니다.
        /// 원소마다 k 를 0 부터 차례로 누산합니다: 스칼라·SSE2 단계는 곱한 뒤 더하고, AVX2·NEON 은 FMA 입니다
        /// (같은 단계 안에서는 순진한 3중 루프와 비트가 같고, FMA 단계와 아닌 단계는 끝자리가 다를 수 있음).
        /// 묶기 임시는 스레드마다 처음 부를 때 한 번 할당해 다시 씁니다(스레드당 약 3.1 MiB).
        void matmul(TensorMutView out, TensorView a, TensorView b, bool transA = false, bool transB = false);

        // ---------------------------------------------------------------- 스레드(yr_tensor_pool.cpp)
        // 텐서 전용 작업 스레드 풀(애셋 IO 풀과 따로). 문턱을 넘는 첫 연산에서 띄우고 프로그램이 끝날 때 멈춰 join 합니다.
        // 연산은 동기 리턴이고 부른 스레드도 같이 일합니다. 나눠도 결과는 단일 스레드와 비트가 같습니다(원소별은 4096 배수 경계,
        // 리덕션은 덩어리 부분 결과를 앞에서부터 합침, 축 리덕션·matmul 은 원소 하나를 한 작업이 맡음).
        // 다음 경우는 그 자리에서 단일 스레드로 돕니다: 단일 스레드 강제, 작업 스레드 0, 일의 양이 문턱 아래,
        // 텐서 작업 안에서 다시 부름(중첩), 다른 스레드가 풀을 쓰는 중. 웹(pthread 없는 빌드)은 늘 단일 스레드입니다.
        // 리덕션을 나눌 때는 덩어리 부분 결과를 담을 임시를 부른 스레드마다 한 번 할당해 다시 씁니다.

        /// 작업 스레드 수(부른 스레드 말고). 기본은 논리 코어 수 − 1. 0 이면 늘 단일 스레드입니다.
        /// 다른 스레드가 연산 중이면 끝날 때까지 기다린 뒤 스레드를 다시 띄웁니다.
        void setWorkerCount(uint32_t workers);
        uint32_t workerCount();
        /// 켜면 문턱과 무관하게 단일 스레드로 돕니다.
        void setSingleThreaded(bool on);
        bool singleThreaded();
        /// 일의 양이 이 값 이상일 때만 나눕니다(TensorWork 의 단위).
        void setParallelThreshold(TensorWork kind, size_t work);
        size_t parallelThreshold(TensorWork kind);
    }

    namespace detail {
        /// 단계마다 한 벌인 커널 표. 원소별 커널은 [begin, end) 범위만 계산합니다(나눠 맡기기는 윗단).
        /// 덩어리 커널은 [begin, end)(길이 TENSOR_REDUCE_CHUNK 이하) 하나의 부분 결과를 냅니다.
        /// 축 커널은 a[k * inner + j] 를 k 의 [kBegin, kEnd) 에 걸쳐 줄여 out[j](j 의 [jBegin, jEnd))에
        /// first 면 쓰고, 아니면 앞 결과와 합칩니다(합·큰 값·작은 값).
        struct TensorKernels {
            void (*add)(float* out, const float* a, const float* b, size_t begin, size_t end);
            void (*sub)(float* out, const float* a, const float* b, size_t begin, size_t end);
            void (*mul)(float* out, const float* a, const float* b, size_t begin, size_t end);
            void (*div)(float* out, const float* a, const float* b, size_t begin, size_t end);
            void (*minimum)(float* out, const float* a, const float* b, size_t begin, size_t end);
            void (*maximum)(float* out, const float* a, const float* b, size_t begin, size_t end);
            void (*addScalar)(float* out, const float* a, float s, size_t begin, size_t end);
            void (*subScalar)(float* out, const float* a, float s, size_t begin, size_t end);
            void (*scalarSub)(float* out, const float* a, float s, size_t begin, size_t end);
            void (*mulScalar)(float* out, const float* a, float s, size_t begin, size_t end);
            void (*divScalar)(float* out, const float* a, float s, size_t begin, size_t end);
            void (*scalarDiv)(float* out, const float* a, float s, size_t begin, size_t end);
            void (*fma)(float* out, const float* a, const float* b, const float* c, size_t begin, size_t end);
            void (*axpy)(float* out, float alpha, const float* x, const float* y, size_t begin, size_t end);
            void (*lerp)(float* out, const float* a, const float* b, float t, size_t begin, size_t end);
            float (*sumChunk)(const float* a, size_t begin, size_t end);
            float (*maxChunk)(const float* a, size_t begin, size_t end);
            float (*minChunk)(const float* a, size_t begin, size_t end);
            float (*dotChunk)(const float* a, const float* b, size_t begin, size_t end);
            void (*sumAxis)(float* out, const float* a, size_t inner, size_t jBegin, size_t jEnd, size_t kBegin, size_t kEnd, bool first);
            void (*maxAxis)(float* out, const float* a, size_t inner, size_t jBegin, size_t jEnd, size_t kBegin, size_t kEnd, bool first);
            void (*minAxis)(float* out, const float* a, size_t inner, size_t jBegin, size_t jEnd, size_t kBegin, size_t kEnd, bool first);
        };

        /// yr_tensor_avx2.cpp 의 표(x86-64 네이티브만). 디스패치(yr_tensor.cpp)만 씁니다.
        extern const TensorKernels TENSOR_KERNELS_AVX2;

        /// 단계마다 한 벌인 matmul 마이크로 커널. a 는 mr 행 묶음(k 마다 mr 개), b 는 nr 열 묶음(k 마다 nr 개)이고,
        /// c[r * ldc + j](r < mr, j < nr)에 k 의 [0, kc) 를 차례로 누산합니다. accumulate 면 c 의 값에 이어서, 아니면 0 부터.
        struct TensorMatmulKernel {
            size_t mr;
            size_t nr;
            void (*micro)(const float* a, const float* b, size_t kc, float* c, size_t ldc, bool accumulate);
        };

        /// yr_tensor_matmul_avx2.cpp 의 커널(x86-64 네이티브만). yr_tensor_matmul.cpp 만 씁니다.
        extern const TensorMatmulKernel TENSOR_MATMUL_AVX2;

        /// 풀이 부르는 작업 하나: ctx 의 [begin, end) 를 계산합니다.
        using TensorTaskFn = void (*)(void* ctx, size_t begin, size_t end);
        /// 이 일을 나눌지(단일 스레드 강제·작업 스레드 0·문턱 아래·중첩이면 false). 바쁨은 보지 않습니다.
        bool tensorShouldParallelize(TensorWork kind, size_t work);
        /// [begin, end) 를 align 배수 경계(begin 기준)의 조각으로 나눠 fn 을 부르고 다 끝나면 돌아옵니다.
        /// 풀이 바쁘거나 중첩이면 그 자리에서 fn(ctx, begin, end) 한 번입니다. 어느 쪽이든 결과가 같게 쓰십시오.
        void tensorParallelFor(size_t begin, size_t end, size_t align, TensorTaskFn fn, void* ctx);
        /// 부른 스레드의 임시 float 배열(n 개 이상, 모자라면 다시 할당, 줄이지 않음).
        float* tensorScratch(size_t n);
    }
}

#endif // YR_TENSOR_H_
