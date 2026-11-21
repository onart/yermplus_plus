#ifndef YR_FUNCTION_H_
#define YR_FUNCTION_H_

// 호출 가능한 것 하나(spec-24 SD 유형 4, std::function 대신). 헤더는 <cstddef>·<new>·<type_traits> 만.
//
//   Function<R(A...)>   람다·함수 포인터·함수 객체를 담음. 복사·이동 됨(담은 것이 복사돼야 함 — std::function 과 같음).
//                       if (f) 로 비었는지. 빈 것을 부르면 정의되지 않음(먼저 검사).
//                       멤버 포인터(&T::f)는 받지 않음 — f(args...) 로 부르므로. 람다로 감싸 넘김.
//
// 저장: 포인터 네 개(32 B, 64 비트) 안에 들고 정렬이 포인터 이하이며 이동이 noexcept 인 것은 객체 안에, 아니면 힙에 하나.
// 호출은 연산 표(함수 포인터 넷)를 한 번 거칩니다. 규칙 19: 새 코드는 되도록 함수 포인터 + 문맥으로 — 이것은 상태를 붙잡는 콜백 자리용.

#include <cstddef>
#include <new>
#include <type_traits>

namespace yr {

    template<class Sig>
    class Function;

    template<class R, class... A>
    class Function<R(A...)> {
        static constexpr size_t INLINE = 4 * sizeof(void*);

        struct Ops {
            R (*call)(void* self, A&&... args);
            void (*copy)(void* dst, const void* src);
            void (*move)(void* dst, void* src) noexcept;
            void (*destroy)(void* self) noexcept;
        };

        template<class F>
        static constexpr bool FITS = sizeof(F) <= INLINE && alignof(F) <= alignof(void*) && std::is_nothrow_move_constructible_v<F>;

        template<class F, bool IN = FITS<F>>
        struct Holder {
            static F& get(void* s) noexcept { return *std::launder(reinterpret_cast<F*>(s)); }
            static R call(void* s, A&&... args) { return static_cast<R>(get(s)(static_cast<A&&>(args)...)); }
            static void copy(void* d, const void* s) { new (d) F(get(const_cast<void*>(s))); }
            static void move(void* d, void* s) noexcept {
                new (d) F(static_cast<F&&>(get(s)));
                get(s).~F();
            }
            static void destroy(void* s) noexcept { get(s).~F(); }
            static constexpr Ops OPS{ &call, &copy, &move, &destroy };
        };
        template<class F>
        struct Holder<F, false> {
            static F& get(void* s) noexcept { return **reinterpret_cast<F**>(s); }
            static R call(void* s, A&&... args) { return static_cast<R>(get(s)(static_cast<A&&>(args)...)); }
            static void copy(void* d, const void* s) { *reinterpret_cast<F**>(d) = new F(get(const_cast<void*>(s))); }
            static void move(void* d, void* s) noexcept {
                *reinterpret_cast<F**>(d) = *reinterpret_cast<F**>(s);
                *reinterpret_cast<F**>(s) = nullptr;
            }
            static void destroy(void* s) noexcept { delete *reinterpret_cast<F**>(s); }
            static constexpr Ops OPS{ &call, &copy, &move, &destroy };
        };

    public:
        Function() noexcept = default;
        Function(std::nullptr_t) noexcept {}
        template<class F, class D = std::decay_t<F>,
                 std::enable_if_t<!std::is_same_v<D, Function> && !std::is_member_pointer_v<D> && std::is_invocable_r_v<R, D&, A...>, int> = 0>
        Function(F&& f) {
            if constexpr (std::is_pointer_v<D>) {
                if (!f) { return; }   // 빈 함수 포인터는 빈 Function
            }
            if constexpr (FITS<D>) { new (buf_) D(static_cast<F&&>(f)); }
            else { *reinterpret_cast<D**>(buf_) = new D(static_cast<F&&>(f)); }
            ops_ = &Holder<D>::OPS;
        }
        Function(const Function& o) : ops_(o.ops_) {
            if (ops_) { ops_->copy(buf_, o.buf_); }
        }
        Function(Function&& o) noexcept : ops_(o.ops_) {
            if (ops_) {
                ops_->move(buf_, o.buf_);
                o.ops_ = nullptr;
            }
        }
        Function& operator=(const Function& o) {
            if (this != &o) {
                Function t(o);
                *this = static_cast<Function&&>(t);
            }
            return *this;
        }
        Function& operator=(Function&& o) noexcept {
            if (this != &o) {
                reset();
                if (o.ops_) {
                    o.ops_->move(buf_, o.buf_);
                    ops_ = o.ops_;
                    o.ops_ = nullptr;
                }
            }
            return *this;
        }
        Function& operator=(std::nullptr_t) noexcept {
            reset();
            return *this;
        }
        template<class F, class D = std::decay_t<F>,
                 std::enable_if_t<!std::is_same_v<D, Function> && !std::is_member_pointer_v<D> && std::is_invocable_r_v<R, D&, A...>, int> = 0>
        Function& operator=(F&& f) {
            *this = Function(static_cast<F&&>(f));
            return *this;
        }
        ~Function() { reset(); }

        explicit operator bool() const noexcept { return ops_ != nullptr; }
        R operator()(A... args) const { return ops_->call(const_cast<unsigned char*>(buf_), static_cast<A&&>(args)...); }
        void swap(Function& o) noexcept {
            Function t(static_cast<Function&&>(o));
            o = static_cast<Function&&>(*this);
            *this = static_cast<Function&&>(t);
        }

    private:
        void reset() noexcept {
            if (ops_) {
                ops_->destroy(buf_);
                ops_ = nullptr;
            }
        }

        alignas(void*) unsigned char buf_[INLINE];
        const Ops* ops_ = nullptr;
    };

    template<class R, class... A>
    bool operator==(const Function<R(A...)>& f, std::nullptr_t) noexcept { return !f; }
    template<class R, class... A>
    bool operator!=(const Function<R(A...)>& f, std::nullptr_t) noexcept { return static_cast<bool>(f); }

}

#endif // YR_FUNCTION_H_
