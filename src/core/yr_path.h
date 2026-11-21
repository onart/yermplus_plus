#ifndef YR_PATH_H_
#define YR_PATH_H_

// 일반 경로(spec-11 M0, std::filesystem::path 의 경로 파싱 자리). '/' 로 나눈 UTF-8 글 위의 글자 단위 연산입니다 — 디스크는 보지 않습니다.
//
//   간직     만들 때 '\' 를 '/' 로 바꾸는 것(모든 플랫폼에서 '\' 도 구분자) 말고는 들어온 글 그대로입니다. 빈 성분·'.'·'..' 도 그대로 두어
//            쓰는 쪽이 검사할 수 있습니다(Debug Parameter 키 검사는 M1 규칙). 정리된 꼴은 normalized() 로 따로 얻습니다.
//   뿌리     뿌리 이름 = 맨 앞 [A-Za-z]: (드라이브, 모든 플랫폼), 뿌리 디렉터리 = 그 뒤(없으면 맨 앞)의 '/' 하나.
//            절대 = 뿌리 디렉터리가 있음("/a"·"C:/a"). "C:a" 는 드라이브가 있는 상대 경로. UNC("//서버/공유")는 따로 다루지 않습니다.
//   성분     뿌리 뒤를 '/' 마다 날것으로 자릅니다: "a//b/" → a·""·b·"". 뿌리만 있거나 빈 경로는 성분 0 개.
//   순서     비교는 [뿌리 이름, 뿌리 디렉터리, 성분…] 열의 사전 순(낱낱은 바이트 순, 짧은 열이 앞)입니다. 그래서 정렬하면 p 의 자손
//            (p.isPrefixOf(q) 인 q)이 p 바로 뒤에 한 범위로 붙습니다("a/b" < "a/b/c" < "a/b!" < "a/bc").
//   대소문자 구분합니다.
//
// 소유는 unique 입니다(String 하나) — 이동만 되고, 복사는 clone() 으로.

#include <cstddef>

#include "yr_string.h"

namespace yr {

    template<class T> struct Hash;

    class Path {
    public:
        Path() noexcept = default;
        Path(const char* z);
        explicit Path(StringView v);
        Path(Path&&) noexcept = default;
        Path& operator=(Path&&) noexcept = default;
        Path(const Path&) = delete;
        Path& operator=(const Path&) = delete;

        Path clone() const { return Path(view()); }
        const String& str() const noexcept { return text_; }
        StringView view() const noexcept { return text_.view(); }
        const char* cStr() const noexcept { return text_.cStr(); }
        bool empty() const noexcept { return text_.empty(); }

        // ---- 뿌리

        /// "C:" 또는 "".
        StringView rootName() const noexcept;
        /// "/" 또는 "".
        StringView rootDirectory() const noexcept;
        /// 뿌리 이름 + 뿌리 디렉터리("C:/"·"/"·"C:"·"").
        StringView rootPath() const noexcept;
        /// 뿌리 뒤.
        StringView relativePart() const noexcept;
        bool hasRootName() const noexcept { return !rootName().empty(); }
        bool hasRootDirectory() const noexcept { return !rootDirectory().empty(); }
        bool isAbsolute() const noexcept { return hasRootDirectory(); }
        bool isRelative() const noexcept { return !isAbsolute(); }

        // ---- 성분(뿌리 뒤, 날것)

        class Iterator {
        public:
            StringView operator*() const noexcept { return StringView(rest_.data(), cut_); }
            Iterator& operator++() noexcept;
            bool operator==(const Iterator& o) const noexcept { return done_ == o.done_ && (done_ || rest_.data() == o.rest_.data()); }
            bool operator!=(const Iterator& o) const noexcept { return !(*this == o); }

        private:
            friend class Path;
            /// 지금 성분부터 끝까지.
            StringView rest_;
            /// 지금 성분 길이(다음 '/' 까지).
            size_t cut_ = 0;
            bool done_ = true;
        };
        Iterator begin() const noexcept;
        Iterator end() const noexcept { return Iterator(); }
        size_t componentCount() const noexcept;

        // ---- 조립(글자 단위)

        /// 마지막 성분과 그 앞 '/'(겹친 것까지, 뿌리는 남김)를 뗀 것: "a/b"→"a", "a"→"", "/a"→"/", "a/b/"→"a/b", "C:a"→"C:".
        Path parent() const;
        /// 마지막 성분(끝이 '/' 면 "", 성분이 없으면 "").
        StringView fileName() const noexcept;
        /// 파일 이름에서 확장자를 뺀 것("a.tar.gz"→"a.tar", ".rc"→".rc", ".."→"..").
        StringView stem() const noexcept;
        /// 마지막 '.' 부터("a.tar.gz"→".gz"). 점이 없거나 맨 앞 하나뿐이거나 "."·".." 이면 "".
        StringView extension() const noexcept;
        /// 붙이기: 오른쪽에 뿌리(이름이나 디렉터리)가 있으면 오른쪽으로 바뀝니다. 아니면 사이에 '/' 하나(이미 '/' 로 끝나거나,
        /// 비었거나, 드라이브만 있으면 넣지 않음). 오른쪽이 비면 '/' 하나가 붙습니다(std 꼴).
        Path join(StringView rhs) const;
        Path& operator/=(StringView rhs);
        /// 정리: 겹친 '/'·끝 '/'·빈 성분·'.' 을 빼고, '..' 는 앞의 보통 성분과 상쇄합니다. 상대 경로 맨 앞의 '..' 는 남기고,
        /// 뿌리 디렉터리 위의 '..' 는 버립니다. 다 지워지면 뿌리만(뿌리도 없으면 "").
        Path normalized() const;

        // ---- 순서(성분 단위)

        /// 성분 단위 접두: 뿌리가 같고 내 성분이 o 의 앞 성분들과 같음. 자기 자신도 참, "a/b" 는 "a/bc" 의 접두가 아님.
        bool isPrefixOf(const Path& o) const noexcept;
        /// 성분 단위 비교(-1·0·1, 위 「순서」).
        int compare(const Path& o) const noexcept;

    private:
        String text_;
    };

    inline Path operator/(const Path& a, StringView b) { return a.join(b); }
    inline bool operator==(const Path& a, const Path& b) noexcept { return a.view() == b.view(); }
    inline bool operator!=(const Path& a, const Path& b) noexcept { return !(a.view() == b.view()); }
    inline bool operator<(const Path& a, const Path& b) noexcept { return a.compare(b) < 0; }
    inline bool operator>(const Path& a, const Path& b) noexcept { return a.compare(b) > 0; }
    inline bool operator<=(const Path& a, const Path& b) noexcept { return a.compare(b) <= 0; }
    inline bool operator>=(const Path& a, const Path& b) noexcept { return a.compare(b) >= 0; }

    /// HashMap 용(글 해시 — 같은 글이면 같은 경로).
    template<> struct Hash<Path> {
        size_t operator()(const Path& p) const noexcept { return StringHash()(p.view()); }
    };

}

#endif
