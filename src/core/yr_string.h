#ifndef YR_STRING_H_
#define YR_STRING_H_

// 글(spec-24 SD 3+5, std::string·std::string_view 대신). 바이트(UTF-8) 글이고 String 은 늘 널로 끝납니다.
//
//   StringView      포인터 + 길이(소유 없음, 널 종료 보장 없음). const char*·String 에서 암시로 만들어집니다.
//   String          16 바이트. 15 바이트까지는 객체 안(SSO, 할당 없음), 길면 포인터 + uint32_t 크기·용량(용량 2^31 미만).
//                   마지막 바이트가 모드: 짧으면 15 - 길이(15 자면 그 바이트가 곧 널), 길면 최상위 비트가 켜짐(리틀 엔디언 전제).
//                   소유는 unique 입니다 — 이동만 되고, 복사는 clone() 으로 드러내 합니다.
//   DeepCopyString  String + 복사 생성·대입(깊은 복사). 복사돼야 하는 기록 구조체의 칸용.
//
// 메서드는 짧은 것(크기·자료·첨자)만 인라인이고 나머지는 yr_string.cpp 에 있습니다. 못 찾으면 NPOS.
// std 와 오가기(호환 층): std::string → String 은 String(s.data(), s.size()), String → std::string 은 std::string(s.data(), s.size()).
// 이 헤더는 STL 을 넣지 않습니다(<cstddef>·<cstdint> 만).

#include <cstddef>
#include <cstdint>

namespace yr {

    class String;

    class StringView {
    public:
        static constexpr size_t NPOS = ~size_t(0);

        constexpr StringView() noexcept = default;
        constexpr StringView(const char* p, size_t n) noexcept : p_(p), n_(n) {}
        /// 널 종료 글(nullptr 이면 빈 글).
        constexpr StringView(const char* z) noexcept : p_(z), n_(z ? __builtin_strlen(z) : 0) {}
        StringView(const String& s) noexcept;

        constexpr const char* data() const noexcept { return p_; }
        constexpr size_t size() const noexcept { return n_; }
        constexpr bool empty() const noexcept { return n_ == 0; }
        constexpr const char* begin() const noexcept { return p_; }
        constexpr const char* end() const noexcept { return p_ + n_; }
        constexpr char operator[](size_t i) const noexcept { return p_[i]; }
        constexpr char front() const noexcept { return p_[0]; }
        constexpr char back() const noexcept { return p_[n_ - 1]; }

        /// [pos, pos + n) 조각(pos 가 크기보다 크면 빈 글, n 은 끝에서 잘림).
        StringView substr(size_t pos, size_t n = NPOS) const noexcept;
        size_t find(StringView needle, size_t from = 0) const noexcept;
        size_t find(char c, size_t from = 0) const noexcept;
        size_t rfind(StringView needle, size_t from = NPOS) const noexcept;
        size_t rfind(char c, size_t from = NPOS) const noexcept;
        size_t findFirstOf(StringView set, size_t from = 0) const noexcept;
        size_t findLastOf(StringView set, size_t from = NPOS) const noexcept;
        size_t findFirstNotOf(StringView set, size_t from = 0) const noexcept;
        size_t findLastNotOf(StringView set, size_t from = NPOS) const noexcept;
        bool startsWith(StringView prefix) const noexcept;
        bool endsWith(StringView suffix) const noexcept;
        bool contains(StringView needle) const noexcept { return find(needle) != NPOS; }
        /// 바이트 사전 순 비교(-1·0·1).
        int compare(StringView o) const noexcept;
        void removePrefix(size_t n) noexcept {
            p_ += n;
            n_ -= n;
        }
        void removeSuffix(size_t n) noexcept { n_ -= n; }

    private:
        const char* p_ = nullptr;
        size_t n_ = 0;
    };

    bool operator==(StringView a, StringView b) noexcept;
    inline bool operator!=(StringView a, StringView b) noexcept { return !(a == b); }
    inline bool operator<(StringView a, StringView b) noexcept { return a.compare(b) < 0; }
    inline bool operator>(StringView a, StringView b) noexcept { return a.compare(b) > 0; }
    inline bool operator<=(StringView a, StringView b) noexcept { return a.compare(b) <= 0; }
    inline bool operator>=(StringView a, StringView b) noexcept { return a.compare(b) >= 0; }

    class String {
    public:
        static constexpr size_t NPOS = StringView::NPOS;

        String() noexcept {
            for (int i = 0; i < 15; ++i) { small_[i] = 0; }
            small_[15] = 15;
        }
        String(const char* z);
        String(const char* p, size_t n);
        explicit String(StringView v);
        /// c 를 n 개.
        String(size_t n, char c);
        String(const String&) = delete;
        String& operator=(const String&) = delete;
        String(String&& o) noexcept;
        String& operator=(String&& o) noexcept;
        String& operator=(StringView v);
        String& operator=(const char* z) { return *this = StringView(z); }
        ~String();

        /// 깊은 복사.
        String clone() const { return String(data(), size()); }
        /// 수 → 글(std::to_string 과 같은 꼴: 정수는 그대로, 실수는 %f).
        static String number(int v);
        static String number(unsigned int v);
        static String number(long v);
        static String number(unsigned long v);
        static String number(long long v);
        static String number(unsigned long long v);
        static String number(float v);
        static String number(double v);

        bool isSmall() const noexcept { return uint8_t(small_[15]) < 0x80; }
        size_t size() const noexcept { return isSmall() ? size_t(15 - small_[15]) : size_t(heap_.size); }
        size_t length() const noexcept { return size(); }
        bool empty() const noexcept { return size() == 0; }
        size_t capacity() const noexcept { return isSmall() ? 15 : size_t(heap_.capacity & 0x7FFFFFFFu); }
        char* data() noexcept { return isSmall() ? small_ : heap_.ptr; }
        const char* data() const noexcept { return isSmall() ? small_ : heap_.ptr; }
        /// 널 종료 글.
        const char* cStr() const noexcept { return data(); }
        char* begin() noexcept { return data(); }
        char* end() noexcept { return data() + size(); }
        const char* begin() const noexcept { return data(); }
        const char* end() const noexcept { return data() + size(); }
        char& operator[](size_t i) noexcept { return data()[i]; }
        char operator[](size_t i) const noexcept { return data()[i]; }
        char& front() noexcept { return data()[0]; }
        char front() const noexcept { return data()[0]; }
        char& back() noexcept { return data()[size() - 1]; }
        char back() const noexcept { return data()[size() - 1]; }
        StringView view() const noexcept { return StringView(data(), size()); }

        void clear() noexcept;
        void reserve(size_t n);
        /// n 바이트로(늘면 c 로 채움).
        void resize(size_t n, char c = '\0');
        String& assign(const char* p, size_t n);
        String& assign(StringView v) { return assign(v.data(), v.size()); }
        String& append(const char* p, size_t n);
        String& append(StringView v) { return append(v.data(), v.size()); }
        String& append(size_t n, char c);
        String& operator+=(StringView v) { return append(v.data(), v.size()); }
        String& operator+=(const char* z) { return append(StringView(z)); }
        String& operator+=(char c) {
            pushBack(c);
            return *this;
        }
        void pushBack(char c);
        void popBack() noexcept;
        /// pos 앞에 v 를 넣습니다(v 는 이 글 밖이어야 함).
        String& insert(size_t pos, StringView v);
        /// [pos, pos + n) 를 뺍니다(n 은 끝에서 잘림).
        String& erase(size_t pos, size_t n = NPOS);
        /// [pos, pos + n) 를 v 로 바꿉니다(v 는 이 글 밖이어야 함).
        String& replace(size_t pos, size_t n, StringView v);

        String substr(size_t pos, size_t n = NPOS) const { return String(view().substr(pos, n)); }
        size_t find(StringView needle, size_t from = 0) const noexcept { return view().find(needle, from); }
        size_t find(char c, size_t from = 0) const noexcept { return view().find(c, from); }
        size_t rfind(StringView needle, size_t from = NPOS) const noexcept { return view().rfind(needle, from); }
        size_t rfind(char c, size_t from = NPOS) const noexcept { return view().rfind(c, from); }
        size_t findFirstOf(StringView set, size_t from = 0) const noexcept { return view().findFirstOf(set, from); }
        size_t findLastOf(StringView set, size_t from = NPOS) const noexcept { return view().findLastOf(set, from); }
        size_t findFirstNotOf(StringView set, size_t from = 0) const noexcept { return view().findFirstNotOf(set, from); }
        size_t findLastNotOf(StringView set, size_t from = NPOS) const noexcept { return view().findLastNotOf(set, from); }
        bool startsWith(StringView prefix) const noexcept { return view().startsWith(prefix); }
        bool endsWith(StringView suffix) const noexcept { return view().endsWith(suffix); }
        bool contains(StringView needle) const noexcept { return view().find(needle) != NPOS; }
        int compare(StringView o) const noexcept { return view().compare(o); }
        void swap(String& o) noexcept;

    private:
        /// 크기 n 을 담을 자리를 마련합니다(내용 n0 바이트는 지킴). 길면 힙으로 옮김. 널 종료는 부르는 쪽.
        char* prepare(size_t n, size_t keep);
        void setSize(size_t n) noexcept;

        struct Heap {
            char* ptr;
#if UINTPTR_MAX == 0xFFFFFFFFu
            /// 32 비트(wasm): capacity 가 마지막 4 바이트(모드 바이트 자리)에 오게 덧댐.
            uint32_t pad;
#endif
            uint32_t size;
            /// 최상위 비트 = 힙 모드(리틀 엔디언에서 small_[15] 의 최상위 비트).
            uint32_t capacity;
        };
        union {
            Heap heap_;
            char small_[16];
        };
    };

    /// HashMap 등의 해시 함수 객체(FNV-1a 64, cpp — Hash<String>·Hash<StringView> 가 이것). std::hash 특수화는 두지 않습니다(헤더에 <functional> 을 넣지 않으려고).
    /// 예: HashMap<String, X>(yr_hash_map.h). String·StringView·const char* 모두 StringView 로 받습니다.
    struct StringHash {
        size_t operator()(StringView v) const noexcept;
    };

    inline StringView::StringView(const String& s) noexcept : p_(s.data()), n_(s.size()) {}

    namespace detail {
        /// 이어 붙이기의 "버려질 String" 판이 String 오른값에만 맞게 거름(<type_traits> 없이). const char* 가 String 으로 바뀌어
        /// 끼어들면 StringView 판과 모호해지므로 왼쪽은 추론으로 받습니다.
        template<class S> struct StringRvalue {};
        template<> struct StringRvalue<String> { using Type = String; };
        String appendMoved(String&& a, StringView b);
        String appendMoved(String&& a, char b);
    }

    /// 이어 붙이기(새 String). 왼쪽이 버려질 String 이면 그 덩이를 이어 씁니다.
    String operator+(StringView a, StringView b);
    String operator+(StringView a, char b);
    String operator+(char a, StringView b);
    template<class S>
    typename detail::StringRvalue<S>::Type operator+(S&& a, StringView b) { return detail::appendMoved(static_cast<String&&>(a), b); }
    template<class S>
    typename detail::StringRvalue<S>::Type operator+(S&& a, char b) { return detail::appendMoved(static_cast<String&&>(a), b); }

    /// String + 복사 생성·대입(깊은 복사).
    class DeepCopyString : public String {
    public:
        DeepCopyString() noexcept = default;
        DeepCopyString(const char* z) : String(z) {}
        DeepCopyString(const char* p, size_t n) : String(p, n) {}
        explicit DeepCopyString(StringView v) : String(v) {}
        DeepCopyString(const DeepCopyString& o) : String(o.data(), o.size()) {}
        DeepCopyString(DeepCopyString&& o) noexcept : String(static_cast<String&&>(o)) {}
        DeepCopyString(String&& o) noexcept : String(static_cast<String&&>(o)) {}
        DeepCopyString& operator=(const DeepCopyString& o) {
            if (this != &o) { assign(o.data(), o.size()); }
            return *this;
        }
        DeepCopyString& operator=(DeepCopyString&& o) noexcept {
            String::operator=(static_cast<String&&>(o));
            return *this;
        }
        DeepCopyString& operator=(String&& o) noexcept {
            String::operator=(static_cast<String&&>(o));
            return *this;
        }
        DeepCopyString& operator=(StringView v) {
            assign(v);
            return *this;
        }
        DeepCopyString& operator=(const char* z) {
            assign(StringView(z));
            return *this;
        }
    };

}

#endif
