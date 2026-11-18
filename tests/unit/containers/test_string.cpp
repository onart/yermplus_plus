// String·StringView·StringHash·DeepCopyString(yr_string.h) 시험 — 거울은 std::string·std::string_view.

#include "test_common.h"

#include <climits>
#include <cstring>
#include <string>
#include <string_view>

#include "../../../src/core/yr_string.h"

using namespace yr;

namespace {

    bool same(const String& a, const std::string& r) {
        if (a.size() != r.size() || a.length() != r.size() || a.empty() != r.empty()) { return false; }
        if (r.size() && std::memcmp(a.data(), r.data(), r.size()) != 0) { return false; }
        if (a.cStr()[a.size()] != '\0') { return false; }   // 늘 널 종료
        if (a.capacity() < a.size()) { return false; }
        if (a.isSmall() && a.size() > 15) { return false; }
        if (size_t(a.end() - a.begin()) != r.size()) { return false; }
        return true;
    }

    std::string piece(Rng& rng, uint32_t maxLen) {
        const char* abc = "abcd";
        std::string s;
        const uint32_t n = rng.below(maxLen + 1);
        for (uint32_t i = 0; i < n; ++i) { s.push_back(abc[rng.below(4)]); }
        return s;
    }

    StringView sv(const std::string& s) { return StringView(s.data(), s.size()); }

    int sign(int v) { return v < 0 ? -1 : (v > 0 ? 1 : 0); }

    void stringRandom(uint64_t seed, int steps) {
        Rng rng(seed);
        String a, b;
        std::string r, rb;
        for (int s = 0; s < steps; ++s) {
            const uint32_t op = rng.below(19);
            const std::string p = piece(rng, rng.below(6) == 0 ? 40 : 12);
            const size_t n = r.size();
            const char c = char('a' + rng.below(4));
            switch (op) {
            case 0:
                a.append(sv(p));
                r.append(p);
                break;
            case 1: {
                const size_t k = rng.below(20);
                a.append(k, c);
                r.append(k, c);
                break;
            }
            case 2:
                if (rng.below(2)) { a.pushBack(c); }
                else { a += c; }
                r.push_back(c);
                break;
            case 3:
                if (n) {
                    a.popBack();
                    r.pop_back();
                }
                break;
            case 4: {
                const size_t pos = rng.below(uint32_t(n + 1));
                a.insert(pos, sv(p));
                r.insert(pos, p);
                break;
            }
            case 5: {
                const size_t pos = rng.below(uint32_t(n + 1));
                const size_t k = rng.below(4) == 0 ? String::NPOS : rng.below(uint32_t(n + 3));
                a.erase(pos, k);
                r.erase(pos, k);
                break;
            }
            case 6: {
                const size_t pos = rng.below(uint32_t(n + 1));
                const size_t k = rng.below(uint32_t(n + 3));
                a.replace(pos, k, sv(p));
                r.replace(pos, k, p);
                break;
            }
            case 7: {
                const size_t m = rng.below(uint32_t(n + 20));
                if (rng.below(2)) {
                    a.resize(m, c);
                    r.resize(m, c);
                }
                else {
                    a.resize(m);
                    r.resize(m);
                }
                break;
            }
            case 8: {
                const size_t m = rng.below(80);
                a.reserve(m);
                CHECK_STEP(s, op, a.capacity() >= m);
                break;
            }
            case 9:
                if (rng.below(10) == 0) {
                    a.clear();
                    r.clear();
                }
                break;
            case 10:
                if (rng.below(2)) { a.assign(sv(p)); }
                else { a = p.c_str(); }
                r = p;
                break;
            case 11: {
                // 자기 조각 덧붙이기(자라도 안전해야 함)
                const size_t pos = rng.below(uint32_t(n + 1));
                const size_t k = rng.below(uint32_t(n - pos + 1));
                a.append(a.view().substr(pos, k));
                r.append(r.substr(pos, k));
                break;
            }
            case 12: {
                // 자기 조각 대입
                const size_t pos = rng.below(uint32_t(n + 1));
                const size_t k = rng.below(uint32_t(n - pos + 1));
                a = a.view().substr(pos, k);
                r = r.substr(pos, k);
                break;
            }
            case 13: {
                String cl = a.clone();
                CHECK_STEP(s, op, same(cl, r) && (n == 0 || cl.data() != a.data()));
                String mv(static_cast<String&&>(a));
                CHECK_STEP(s, op, a.empty() && a.isSmall() && a.cStr()[0] == '\0');   // 이동된 쪽은 빈 글
                a = static_cast<String&&>(cl);
                CHECK_STEP(s, op, cl.empty() && same(mv, r));
                break;
            }
            case 14:
                a.swap(b);
                r.swap(rb);
                break;
            case 15:
                switch (rng.below(4)) {
                case 0: a = a.view() + sv(p); r = r + p; break;
                case 1: a = static_cast<String&&>(a) + sv(p); r = r + p; break;
                case 2: a = static_cast<String&&>(a) + c; r = r + c; break;
                default: a = c + a.view(); r = c + r; break;
                }
                break;
            case 16: {
                const size_t pos = rng.below(uint32_t(n + 1));
                const size_t k = rng.below(3) == 0 ? String::NPOS : rng.below(uint32_t(n + 3));
                const String sub = a.substr(pos, k);
                CHECK_STEP(s, op, same(sub, r.substr(pos, k)));
                break;
            }
            case 17:
                a += p.c_str();
                r += p;
                break;
            case 18:
                if (n) {
                    const size_t pos = rng.below(uint32_t(n));
                    a[pos] = c;
                    r[pos] = c;
                }
                break;
            default: break;
            }
            CHECK_STEP(s, op, same(a, r));
            CHECK_STEP(s, op, same(b, rb));
            CHECK_STEP(s, op, (a.view() == sv(r)) && sign(a.compare(sv(rb))) == sign(r.compare(rb)));
        }
    }

    /// 찾기 계열을 std::string_view 와 견줌(작은 글자 모음이라 맞는 것이 많음).
    void findFamily(uint64_t seed, int rounds) {
        Rng rng(seed);
        const size_t NP = StringView::NPOS;
        static_assert(StringView::NPOS == std::string_view::npos, "NPOS");
        for (int t = 0; t < rounds; ++t) {
            const std::string hs = [&] {
                std::string s;
                const uint32_t n = rng.below(13);
                for (uint32_t i = 0; i < n; ++i) { s.push_back(char('a' + rng.below(2))); }
                return s;
            }();
            const std::string nd = [&] {
                std::string s;
                const uint32_t n = rng.below(4);
                for (uint32_t i = 0; i < n; ++i) { s.push_back(char('a' + rng.below(3))); }
                return s;
            }();
            const std::string_view rh(hs), rn(nd);
            const StringView h = sv(hs), nv = sv(nd);
            const char c = char('a' + rng.below(3));
            const size_t from = rng.below(5) == 0 ? NP : rng.below(uint32_t(hs.size() + 3));
            CHECK_STEP(t, 0, h.find(nv, from) == rh.find(rn, from));
            CHECK_STEP(t, 1, h.find(c, from) == rh.find(c, from));
            CHECK_STEP(t, 2, h.rfind(nv, from) == rh.rfind(rn, from));
            CHECK_STEP(t, 3, h.rfind(c, from) == rh.rfind(c, from));
            CHECK_STEP(t, 4, h.findFirstOf(nv, from) == rh.find_first_of(rn, from));
            CHECK_STEP(t, 5, h.findLastOf(nv, from) == rh.find_last_of(rn, from));
            CHECK_STEP(t, 6, h.findFirstNotOf(nv, from) == rh.find_first_not_of(rn, from));
            CHECK_STEP(t, 7, h.findLastNotOf(nv, from) == rh.find_last_not_of(rn, from));
            CHECK_STEP(t, 8, h.find(nv) == rh.find(rn) && h.rfind(nv) == rh.rfind(rn));
            CHECK_STEP(t, 9, h.startsWith(nv) == (rh.substr(0, rn.size()) == rn));
            CHECK_STEP(t, 10, h.endsWith(nv) == (rh.size() >= rn.size() && rh.substr(rh.size() - rn.size()) == rn));
            CHECK_STEP(t, 11, h.contains(nv) == (rh.find(rn) != std::string_view::npos));
            CHECK_STEP(t, 12, sign(h.compare(nv)) == sign(rh.compare(rn)));
            CHECK_STEP(t, 13, (h == nv) == (rh == rn) && (h != nv) == (rh != rn) && (h < nv) == (rh < rn) && (h > nv) == (rh > rn) &&
                                  (h <= nv) == (rh <= rn) && (h >= nv) == (rh >= rn));
            if (from <= hs.size()) {
                const size_t k = rng.below(3) == 0 ? NP : rng.below(uint32_t(hs.size() + 2));
                const StringView sub = h.substr(from, k);
                const std::string_view rs = rh.substr(from, k);
                CHECK_STEP(t, 14, sub.size() == rs.size() && (rs.empty() || std::memcmp(sub.data(), rs.data(), rs.size()) == 0));
            }
            else {
                CHECK_STEP(t, 15, h.substr(from).empty());   // 넘는 pos 는 빈 글(std 는 예외)
            }
            // String 쪽 감싸개도 같은 답
            const String hs2(h);
            CHECK_STEP(t, 16, hs2.find(nv, from) == rh.find(rn, from) && hs2.rfind(c, from) == rh.rfind(c, from) &&
                                  hs2.findLastNotOf(nv, from) == rh.find_last_not_of(rn, from) && hs2.startsWith(nv) == h.startsWith(nv));
        }
    }

    void edges() {
        // 빈 글
        {
            String e;
            CHECK(e.empty() && e.size() == 0 && e.isSmall() && e.capacity() == 15 && e.cStr()[0] == '\0' && e.begin() == e.end());
            e.clear();
            e.erase(0);
            e.erase(5, 2);   // 넘는 pos 는 그대로
            CHECK(e.empty());
            String c = e.clone();
            CHECK(c.empty() && c.isSmall());
            const String z(static_cast<const char*>(nullptr));
            CHECK(z.empty());
            CHECK(e == "" && e.view().empty());
            const StringView d;   // 기본 뷰(nullptr, 0)
            CHECK(d.empty() && d.find("") == 0 && d.find('a') == StringView::NPOS && d.rfind('a') == StringView::NPOS &&
                  d.findLastOf("a") == StringView::NPOS && d.substr(0).empty() && d.compare(StringView("")) == 0);
        }
        // SSO 경계: 15 자는 안, 16 자는 힙
        {
            String s15("123456789012345");
            CHECK(s15.size() == 15 && s15.isSmall() && s15.cStr()[15] == '\0');
            s15.pushBack('6');
            CHECK(s15.size() == 16 && !s15.isSmall() && s15.capacity() == 31 && std::strcmp(s15.cStr(), "1234567890123456") == 0);
            s15.popBack();
            CHECK(s15.size() == 15 && !s15.isSmall());   // 줄어도 힙에 남음
            s15.clear();
            CHECK(s15.empty() && s15.cStr()[0] == '\0' && s15.capacity() == 31);
            String big(40, 'x');
            CHECK(big.size() == 40 && !big.isSmall() && big[39] == 'x');
            String moved(static_cast<String&&>(big));
            CHECK(big.empty() && big.isSmall() && moved.size() == 40);
            String& alias = moved;
            moved = static_cast<String&&>(alias);   // 자기 이동 대입: 그대로
            CHECK(moved.size() == 40 && moved[0] == 'x');
            // reserve 뒤 그만큼 덧붙여도 자리 그대로
            String r;
            r.reserve(100);
            const char* p0 = r.data();
            for (int i = 0; i < 100; ++i) { r.pushBack('q'); }
            CHECK(r.data() == p0 && r.size() == 100 && r.capacity() == 100);
            r.pushBack('w');
            CHECK(r.capacity() == 200 && r.size() == 101 && r.back() == 'w' && r.front() == 'q');
        }
        // 만들기·뷰
        {
            String a("abc", 2);
            CHECK(a == "ab" && a.length() == 2);
            String b(StringView("hello world").substr(6));
            CHECK(b == "world");
            String c(3, 'z');
            CHECK(c == "zzz");
            StringView v("  trim  ");
            v.removePrefix(2);
            v.removeSuffix(2);
            CHECK(v == "trim" && v.front() == 't' && v.back() == 'm' && v[1] == 'r');
            String w = String("ab") + StringView("cd");
            CHECK(w == "abcd");
            String moveCat = static_cast<String&&>(w) + "efghijklmnopqrstu";   // 버려질 왼쪽의 덩이를 이어 씀
            CHECK(moveCat == "abcdefghijklmnopqrstu");
            CHECK((StringView("x") + 'y') == "xy" && ('y' + StringView("x")) == "yx");
            DeepCopyString d1("deep copy string that is long");
            DeepCopyString d2(d1);
            CHECK(d2 == d1.view() && d2.data() != d1.data());
            DeepCopyString d3;
            d3 = d1;
            d3 += "!";
            CHECK(d1 == "deep copy string that is long" && d3.endsWith("!"));
            DeepCopyString& dAlias = d3;
            d3 = dAlias;
            CHECK(d3.size() == d1.size() + 1);
            d3 = "short";
            CHECK(d3 == "short");
        }
        // 수 → 글: std::to_string 과 같은 꼴
        {
            const int is[] = { 0, 1, -1, 123456, INT_MAX, INT_MIN };
            for (int v : is) { CHECK(String::number(v) == sv(std::to_string(v))); }
            CHECK(String::number(UINT_MAX) == sv(std::to_string(UINT_MAX)));
            CHECK(String::number(LONG_MIN) == sv(std::to_string(LONG_MIN)));
            CHECK(String::number(ULONG_MAX) == sv(std::to_string(ULONG_MAX)));
            CHECK(String::number(LLONG_MIN) == sv(std::to_string(LLONG_MIN)));
            CHECK(String::number(ULLONG_MAX) == sv(std::to_string(ULLONG_MAX)));
            const double ds[] = { 0.0, -0.5, 3.14159265, 1e20, -123456.789 };
            for (double v : ds) { CHECK(String::number(v) == sv(std::to_string(v))); }
            CHECK(String::number(2.5f) == sv(std::to_string(2.5f)));
            CHECK(String::number(1e300).size() > 300);   // 긴 %f 도 잘리지 않음
        }
        // StringHash: FNV-1a 64, String·StringView·const char* 가 같은 답
        {
            const StringHash h;
            CHECK(h("") == size_t(0xcbf29ce484222325ull));
            CHECK(h("a") == size_t(0xaf63dc4c8601ec8cull));
            CHECK(h("foobar") == size_t(0x85944171f73967e8ull));
            const String s("a long key that lives on the heap");
            CHECK(h(s) == h(StringView("a long key that lives on the heap")) && h(s) == h(s.cStr()));
            CHECK(h("ab") != h("ba"));
        }
    }
}

void testString() {
    stringRandom(11, 30000);
    stringRandom(12, 30000);
    findFamily(13, 40000);
    edges();
}
