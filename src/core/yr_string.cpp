#include "yr_string.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "yr_log.h"

namespace yr {

    size_t StringHash::operator()(StringView v) const noexcept {
        uint64_t h = 14695981039346656037ull;
        for (size_t i = 0; i < v.size(); ++i) {
            h ^= uint8_t(v[i]);
            h *= 1099511628211ull;
        }
        return size_t(h);
    }

    // ---------------------------------------------------------------- StringView

    StringView StringView::substr(size_t pos, size_t n) const noexcept {
        if (pos > n_) { return StringView(p_ + n_, 0); }
        const size_t left = n_ - pos;
        return StringView(p_ + pos, n < left ? n : left);
    }

    size_t StringView::find(StringView needle, size_t from) const noexcept {
        if (needle.n_ == 0) { return from <= n_ ? from : NPOS; }
        if (needle.n_ > n_) { return NPOS; }
        const size_t last = n_ - needle.n_;
        for (size_t i = from; i <= last; ++i) {
            if (p_[i] == needle.p_[0] && std::memcmp(p_ + i, needle.p_, needle.n_) == 0) { return i; }
        }
        return NPOS;
    }

    size_t StringView::find(char c, size_t from) const noexcept {
        if (from >= n_) { return NPOS; }
        const void* hit = std::memchr(p_ + from, c, n_ - from);
        return hit ? size_t(static_cast<const char*>(hit) - p_) : NPOS;
    }

    size_t StringView::rfind(StringView needle, size_t from) const noexcept {
        if (needle.n_ > n_) { return NPOS; }
        size_t i = n_ - needle.n_;
        if (from < i) { i = from; }
        for (;; --i) {
            if (std::memcmp(p_ + i, needle.p_, needle.n_) == 0) { return i; }
            if (i == 0) { return NPOS; }
        }
    }

    size_t StringView::rfind(char c, size_t from) const noexcept {
        if (n_ == 0) { return NPOS; }
        size_t i = from < n_ - 1 ? from : n_ - 1;
        for (;; --i) {
            if (p_[i] == c) { return i; }
            if (i == 0) { return NPOS; }
        }
    }

    size_t StringView::findFirstOf(StringView set, size_t from) const noexcept {
        for (size_t i = from; i < n_; ++i) {
            if (set.n_ && std::memchr(set.p_, p_[i], set.n_)) { return i; }
        }
        return NPOS;
    }

    size_t StringView::findLastOf(StringView set, size_t from) const noexcept {
        if (n_ == 0) { return NPOS; }
        size_t i = from < n_ - 1 ? from : n_ - 1;
        for (;; --i) {
            if (set.n_ && std::memchr(set.p_, p_[i], set.n_)) { return i; }
            if (i == 0) { return NPOS; }
        }
    }

    size_t StringView::findFirstNotOf(StringView set, size_t from) const noexcept {
        for (size_t i = from; i < n_; ++i) {
            if (!set.n_ || !std::memchr(set.p_, p_[i], set.n_)) { return i; }
        }
        return NPOS;
    }

    size_t StringView::findLastNotOf(StringView set, size_t from) const noexcept {
        if (n_ == 0) { return NPOS; }
        size_t i = from < n_ - 1 ? from : n_ - 1;
        for (;; --i) {
            if (!set.n_ || !std::memchr(set.p_, p_[i], set.n_)) { return i; }
            if (i == 0) { return NPOS; }
        }
    }

    bool StringView::startsWith(StringView prefix) const noexcept {
        return prefix.n_ <= n_ && (prefix.n_ == 0 || std::memcmp(p_, prefix.p_, prefix.n_) == 0);
    }

    bool StringView::endsWith(StringView suffix) const noexcept {
        return suffix.n_ <= n_ && (suffix.n_ == 0 || std::memcmp(p_ + n_ - suffix.n_, suffix.p_, suffix.n_) == 0);
    }

    int StringView::compare(StringView o) const noexcept {
        const size_t n = n_ < o.n_ ? n_ : o.n_;
        const int c = n ? std::memcmp(p_, o.p_, n) : 0;
        if (c != 0) { return c < 0 ? -1 : 1; }
        return n_ < o.n_ ? -1 : (n_ > o.n_ ? 1 : 0);
    }

    bool operator==(StringView a, StringView b) noexcept {
        return a.size() == b.size() && (a.size() == 0 || std::memcmp(a.data(), b.data(), a.size()) == 0);
    }

    // ---------------------------------------------------------------- String

    namespace {
        constexpr uint32_t HEAP_BIT = 0x80000000u;
        constexpr size_t LIMIT = 0x7FFFFFFFu;
    }

    String::String(const char* z) : String() {
        if (z) { assign(z, std::strlen(z)); }
    }
    String::String(const char* p, size_t n) : String() { assign(p, n); }
    String::String(StringView v) : String() { assign(v.data(), v.size()); }
    String::String(size_t n, char c) : String() { append(n, c); }

    String::String(String&& o) noexcept {
        std::memcpy(static_cast<void*>(this), &o, sizeof(String));
        for (int i = 0; i < 15; ++i) { o.small_[i] = 0; }
        o.small_[15] = 15;
    }

    String& String::operator=(String&& o) noexcept {
        if (this != &o) {
            if (!isSmall()) { std::free(heap_.ptr); }
            std::memcpy(static_cast<void*>(this), &o, sizeof(String));
            for (int i = 0; i < 15; ++i) { o.small_[i] = 0; }
            o.small_[15] = 15;
        }
        return *this;
    }

    String& String::operator=(StringView v) {
        // v 가 이 글의 조각일 수 있음: 먼저 자리를 바꾸지 않는 길(memmove)로
        return assign(v.data(), v.size());
    }

    String::~String() {
        if (!isSmall()) { std::free(heap_.ptr); }
    }

    String String::number(int v) {
        char b[16];
        const int n = std::snprintf(b, sizeof(b), "%d", v);
        return String(b, size_t(n));
    }
    String String::number(unsigned int v) {
        char b[16];
        const int n = std::snprintf(b, sizeof(b), "%u", v);
        return String(b, size_t(n));
    }
    String String::number(long v) {
        char b[24];
        const int n = std::snprintf(b, sizeof(b), "%ld", v);
        return String(b, size_t(n));
    }
    String String::number(unsigned long v) {
        char b[24];
        const int n = std::snprintf(b, sizeof(b), "%lu", v);
        return String(b, size_t(n));
    }
    String String::number(long long v) {
        char b[24];
        const int n = std::snprintf(b, sizeof(b), "%lld", v);
        return String(b, size_t(n));
    }
    String String::number(unsigned long long v) {
        char b[24];
        const int n = std::snprintf(b, sizeof(b), "%llu", v);
        return String(b, size_t(n));
    }
    String String::number(float v) { return number(double(v)); }
    String String::number(double v) {
        char b[512];
        const int n = std::snprintf(b, sizeof(b), "%f", v);
        return String(b, size_t(n) < sizeof(b) ? size_t(n) : sizeof(b) - 1);
    }

    char* String::prepare(size_t n, size_t keep) {
        if (n > LIMIT) {
            YR_DEBUG_ALERT("[string] length exceeds 2^31-1", n);
            std::abort();
        }
        if (n <= capacity()) { return data(); }
        // 힙: max(n, 용량 × 2, 31) + 널
        size_t cap = capacity() * 2;
        if (cap < 31) { cap = 31; }
        if (cap < n) { cap = n; }
        if (cap > LIMIT) { cap = LIMIT; }
        char* p = static_cast<char*>(std::malloc(cap + 1));
        if (!p) {
            YR_DEBUG_ALERT("[string] allocation failed", cap + 1);
            std::abort();
        }
        const size_t old = size();
        std::memcpy(p, data(), keep < old ? keep : old);
        if (!isSmall()) { std::free(heap_.ptr); }
        heap_.ptr = p;
        heap_.size = uint32_t(keep < old ? keep : old);
        heap_.capacity = uint32_t(cap) | HEAP_BIT;
        return p;
    }

    void String::setSize(size_t n) noexcept {
        if (isSmall()) {
            small_[n] = 0;
            small_[15] = char(15 - n);   // n == 15 이면 이 바이트가 곧 널
        }
        else {
            heap_.ptr[n] = 0;
            heap_.size = uint32_t(n);
        }
    }

    void String::clear() noexcept { setSize(0); }

    void String::reserve(size_t n) {
        if (n > capacity()) { prepare(n, size()); setSize(size()); }
    }

    void String::resize(size_t n, char c) {
        const size_t s = size();
        char* d = prepare(n, s);
        if (n > s) { std::memset(d + s, c, n - s); }
        setSize(n);
    }

    String& String::assign(const char* p, size_t n) {
        const char* d0 = data();
        if (p >= d0 && p < d0 + size()) {
            // 이 글의 조각: 앞으로 옮김(자리는 이미 충분)
            std::memmove(data(), p, n);
            setSize(n);
            return *this;
        }
        char* d = prepare(n, 0);
        if (n) { std::memcpy(d, p, n); }
        setSize(n);
        return *this;
    }

    String& String::append(const char* p, size_t n) {
        if (n == 0) { return *this; }
        const size_t s = size();
        const char* d0 = data();
        if (p >= d0 && p < d0 + s) {
            // 이 글의 조각을 덧붙임: 자랄 때 사라지므로 먼저 따로 둠
            String keep(p, n);
            char* d = prepare(s + n, s);
            std::memcpy(d + s, keep.data(), n);
        }
        else {
            char* d = prepare(s + n, s);
            std::memcpy(d + s, p, n);
        }
        setSize(s + n);
        return *this;
    }

    String& String::append(size_t n, char c) {
        const size_t s = size();
        char* d = prepare(s + n, s);
        std::memset(d + s, c, n);
        setSize(s + n);
        return *this;
    }

    void String::pushBack(char c) {
        const size_t s = size();
        char* d = prepare(s + 1, s);
        d[s] = c;
        setSize(s + 1);
    }

    void String::popBack() noexcept { setSize(size() - 1); }

    String& String::insert(size_t pos, StringView v) {
        const size_t s = size();
        if (pos > s) { pos = s; }
        char* d = prepare(s + v.size(), s);
        std::memmove(d + pos + v.size(), d + pos, s - pos);
        if (v.size()) { std::memcpy(d + pos, v.data(), v.size()); }
        setSize(s + v.size());
        return *this;
    }

    String& String::erase(size_t pos, size_t n) {
        const size_t s = size();
        if (pos >= s) { return *this; }
        if (n > s - pos) { n = s - pos; }
        char* d = data();
        std::memmove(d + pos, d + pos + n, s - pos - n);
        setSize(s - n);
        return *this;
    }

    String& String::replace(size_t pos, size_t n, StringView v) {
        const size_t s = size();
        if (pos > s) { pos = s; }
        if (n > s - pos) { n = s - pos; }
        const size_t ns = s - n + v.size();
        char* d = prepare(ns, s);
        std::memmove(d + pos + v.size(), d + pos + n, s - pos - n);
        if (v.size()) { std::memcpy(d + pos, v.data(), v.size()); }
        setSize(ns);
        return *this;
    }

    void String::swap(String& o) noexcept {
        unsigned char t[sizeof(String)];
        std::memcpy(t, static_cast<void*>(this), sizeof(String));
        std::memcpy(static_cast<void*>(this), &o, sizeof(String));
        std::memcpy(static_cast<void*>(&o), t, sizeof(String));
    }

    String operator+(StringView a, StringView b) {
        String r;
        r.reserve(a.size() + b.size());
        r.append(a);
        r.append(b);
        return r;
    }
    String detail::appendMoved(String&& a, StringView b) {
        a.append(b);
        return static_cast<String&&>(a);
    }
    String operator+(StringView a, char b) {
        String r;
        r.reserve(a.size() + 1);
        r.append(a);
        r.pushBack(b);
        return r;
    }
    String detail::appendMoved(String&& a, char b) {
        a.pushBack(b);
        return static_cast<String&&>(a);
    }
    String operator+(char a, StringView b) {
        String r;
        r.reserve(b.size() + 1);
        r.pushBack(a);
        r.append(b);
        return r;
    }

    static_assert(sizeof(String) == 16, "String 은 16 바이트");

}
