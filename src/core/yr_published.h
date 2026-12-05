#ifndef YR_PUBLISHED_H_
#define YR_PUBLISHED_H_

// 게시 포인터(spec-36): 읽기 많고 쓰기 드문 자료를 잠금 없이 읽게 합니다. 쓰는 쪽은 새 판을 통째로 만들어 내보내고(쓰기 시 복사),
// 읽는 쪽은 지금 판을 원자 load 하나(acquire)로 집습니다.
//
//   Published<T> p;
//   const T* now = p.load();                 // 아무 스레드에서나, 잠금 없음. 아직 게시 전이면 nullptr
//   p.publish(makeUnique<T>(...));           // 쓰는 쪽. 쓰기끼리의 차례는 부르는 쪽 잠금이 지킵니다
//
// 옛 판은 지우지 않고 사슬에 들고 있다가 소멸자(또는 reset)에서 함께 지웁니다 — 읽던 스레드가 옛 판을 계속 봐도 안전합니다.
// 그래서 판 수가 작고 한정된 자리(변형 목록처럼 판 수 ≤ 변형 수, 드물게 바뀌는 설정)에만 씁니다. 판이 끝없이 바뀌는 자리는 맞지 않습니다.
// reset 과 소멸은 읽는 스레드가 없을 때만 합니다.
//
// publish 는 release() 로 소유를 넘기는 것(UniquePtr<T>)을 받습니다. 이 헤더는 소유 헤더를 넣지 않습니다(규칙 20 — 템플릿이
// release() 만 부르므로 완전한 타입이 필요 없음). 복사·이동 없음.

namespace yr {

    namespace detail {
        /// 비템플릿 핵심(yr_published.cpp): 지금 판(원자, 불투명 저장소)과 모든 판의 사슬(쓰는 쪽만).
        class PublishedCore {
        public:
            explicit PublishedCore(void (*destroy)(void*)) noexcept;
            ~PublishedCore();
            PublishedCore(const PublishedCore&) = delete;
            PublishedCore& operator=(const PublishedCore&) = delete;

            void* load() const noexcept;
            /// next 를 지금 판으로 내보내고 사슬에 둡니다(소유를 가져감).
            void publish(void* next) noexcept;
            /// 모든 판을 지우고 지금 판을 비웁니다.
            void reset() noexcept;

        private:
            struct Link;
            alignas(8) unsigned char current_[8];   // std::atomic<void*>
            Link* chain_ = nullptr;                 // 새 판이 앞
            void (*destroy_)(void*);
        };
    }

    template<class T>
    class Published {
    public:
        Published() noexcept : core_([](void* p) { delete static_cast<T*>(p); }) {}
        Published(const Published&) = delete;
        Published& operator=(const Published&) = delete;

        /// 지금 판(없으면 nullptr). 돌려받은 판은 이 객체가 살아 있는 동안 유효합니다.
        const T* load() const noexcept { return static_cast<const T*>(core_.load()); }
        /// 새 판을 내보냅니다. owner 는 release() 로 T* 를 넘기는 소유자(UniquePtr<T>).
        template<class Owner>
        void publish(Owner&& owner) noexcept { T* p = owner.release(); core_.publish(p); }
        /// 모든 판을 지웁니다(읽는 스레드가 없을 때만).
        void reset() noexcept { core_.reset(); }

    private:
        detail::PublishedCore core_;
    };

}

#endif // YR_PUBLISHED_H_
