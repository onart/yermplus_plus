// 일반 경로(PATH 노드, yr_path.h — spec-11 M0) CPU 단위 시험. tests/unit/path/build.bat 이 MSVC 로 직접 빌드합니다.
//   만들기('\' → '/'), 뿌리 이름·뿌리 디렉터리·뿌리·상대 부분·절대 여부, 날것 성분 훑기(빈 성분 간직)·성분 수, 부모·파일 이름·stem·확장자,
//   붙이기(오른쪽 뿌리면 바뀜·드라이브만·빈 오른쪽), 정리(겹친·끝 '/'·'.'·'..' 상쇄·상대 앞 '..' 남김·뿌리 위 '..' 버림),
//   성분 단위 접두, 비교 순서, 무작위 경로 묶음: 비교의 전순서 성질(반대칭·추이·같음 = 글 같음), 정렬 뒤 자손이 한 범위로 붙는지,
//   Hash<Path>(HashMap), unique 소유(이동·clone).

#include "yr_path.h"

#include "yr_algorithm.h"
#include "yr_array.h"
#include "yr_hash_map.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>

using namespace yr;

static int g_checks = 0;
static int g_failed = 0;
static const bool g_stopFirst = std::getenv("YR_STOP_FIRST") != nullptr;
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); std::fflush(stdout); if (g_stopFirst) { std::_Exit(1); } } } while (0)

struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed) {}
    uint64_t next() {
        uint64_t z = (s += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    }
    uint32_t below(uint32_t n) { return n ? uint32_t(next() % n) : 0; }
};

/// 성분을 '|' 로 이어 붙인 글(빈 성분이 보이게).
static String joinedComponents(const Path& p) {
    String out;
    bool first = true;
    for (StringView c : p) {
        if (!first) { out.pushBack('|'); }
        first = false;
        out.append(c);
    }
    return out;
}

static void testConstruct() {
    CHECK(Path("a\\b\\c").view() == "a/b/c");
    CHECK(Path("C:\\x").view() == "C:/x");
    CHECK(Path().empty() && Path("").empty());
    CHECK(Path(StringView("ab", 1)).view() == "a");
    CHECK(Path("a//b/./..").view() == "a//b/./..");   // 그 밖은 그대로
    Path a("x/y");
    Path b = a.clone();
    CHECK(b == a && b.cStr() != a.cStr());
    Path c = static_cast<Path&&>(a);
    CHECK(c.view() == "x/y" && a.empty());
}

static void testRoot() {
    struct Row { const char* p; const char* name; const char* dir; const char* root; const char* rel; bool abs; };
    const Row rows[] = {
        { "", "", "", "", "", false },
        { "/", "", "/", "/", "", true },
        { "a", "", "", "", "a", false },
        { "/a", "", "/", "/", "a", true },
        { "//a", "", "/", "/", "/a", true },
        { "C:", "C:", "", "C:", "", false },
        { "C:/", "C:", "/", "C:/", "", true },
        { "C:a", "C:", "", "C:", "a", false },
        { "c:\\x\\y", "c:", "/", "c:/", "x/y", true },
        { "z:/", "z:", "/", "z:/", "", true },
        { "1:/a", "", "", "", "1:/a", false },
        { "C", "", "", "", "C", false },
        { "ab:c", "", "", "", "ab:c", false },
    };
    for (const Row& r : rows) {
        const Path p(r.p);
        CHECK(p.rootName() == r.name);
        CHECK(p.rootDirectory() == r.dir);
        CHECK(p.rootPath() == r.root);
        CHECK(p.relativePart() == r.rel);
        CHECK(p.isAbsolute() == r.abs && p.isRelative() == !r.abs);
        CHECK(p.hasRootName() == (r.name[0] != 0) && p.hasRootDirectory() == (r.dir[0] != 0));
    }
}

static void testComponents() {
    struct Row { const char* p; const char* comps; size_t n; };
    const Row rows[] = {
        { "", "", 0 },
        { "/", "", 0 },
        { "C:", "", 0 },
        { "C:/", "", 0 },
        { "a", "a", 1 },
        { "a/b/c", "a|b|c", 3 },
        { "/a/b", "a|b", 2 },
        { "C:/a/b", "a|b", 2 },
        { "C:a", "a", 1 },
        { "a//b/", "a||b|", 4 },
        { "a/", "a|", 2 },
        { "//a", "|a", 2 },
        { "./..", ".|..", 2 },
        { "a\\b", "a|b", 2 },
    };
    for (const Row& r : rows) {
        const Path p(r.p);
        CHECK(joinedComponents(p) == r.comps);
        CHECK(p.componentCount() == r.n);
        size_t n = 0;
        for (StringView c : p) { (void)c; ++n; }
        CHECK(n == r.n);
    }
    CHECK(Path("a").begin() != Path("a").end());
    const Path e("");
    CHECK(e.begin() == e.end());
}

static void testParentAndNames() {
    struct Row { const char* p; const char* parent; const char* name; const char* stem; const char* ext; };
    const Row rows[] = {
        { "", "", "", "", "" },
        { "a", "", "a", "a", "" },
        { "a/b", "a", "b", "b", "" },
        { "a/b/", "a/b", "", "", "" },
        { "a//b", "a", "b", "b", "" },
        { "/a", "/", "a", "a", "" },
        { "/", "/", "", "", "" },
        { "//a", "/", "a", "a", "" },
        { "C:", "C:", "", "", "" },
        { "C:a", "C:", "a", "a", "" },
        { "C:/a/b.txt", "C:/a", "b.txt", "b", ".txt" },
        { "a/x.tar.gz", "a", "x.tar.gz", "x.tar", ".gz" },
        { ".rc", "", ".rc", ".rc", "" },
        { "a/.rc.bak", "a", ".rc.bak", ".rc", ".bak" },
        { "..", "", "..", "..", "" },
        { "a/.", "a", ".", ".", "" },
        { "a.", "", "a.", "a", "." },
        { "a/b..c", "a", "b..c", "b.", ".c" },
    };
    for (const Row& r : rows) {
        const Path p(r.p);
        CHECK(p.parent().view() == r.parent);
        CHECK(p.fileName() == r.name);
        CHECK(p.stem() == r.stem);
        CHECK(p.extension() == r.ext);
    }
}

static void testJoin() {
    struct Row { const char* a; const char* b; const char* out; };
    const Row rows[] = {
        { "a", "b", "a/b" },
        { "a/", "b", "a/b" },
        { "", "b", "b" },
        { "", "", "" },
        { "a", "", "a/" },
        { "a/", "", "a/" },
        { "/", "a", "/a" },
        { "C:", "a", "C:a" },
        { "C:/", "a", "C:/a" },
        { "a", "/b", "/b" },
        { "a", "D:x", "D:x" },
        { "a", "b\\c", "a/b/c" },
        { "a/b", "../c", "a/b/../c" },
    };
    for (const Row& r : rows) {
        const Path a(r.a);
        CHECK(a.join(r.b).view() == r.out);
        CHECK((a / r.b).view() == r.out);
        Path c = a.clone();
        c /= r.b;
        CHECK(c.view() == r.out);
    }
}

static void testNormalized() {
    struct Row { const char* p; const char* out; };
    const Row rows[] = {
        { "", "" },
        { ".", "" },
        { "a", "a" },
        { "a/./b/../c", "a/c" },
        { "a//b/", "a/b" },
        { "a\\.\\b", "a/b" },
        { "../a", "../a" },
        { "../../a/..", "../.." },
        { "a/../../b", "../b" },
        { "a/..", "" },
        { "/..", "/" },
        { "/../a", "/a" },
        { "//a//", "/a" },
        { "C:/x/..", "C:/" },
        { "C:/../..", "C:/" },
        { "C:a/..", "C:" },
        { "C:..", "C:.." },
        { "a/b/c/../../d/./", "a/d" },
    };
    for (const Row& r : rows) {
        const Path n = Path(r.p).normalized();
        CHECK(n.view() == r.out);
        // 정리는 멱등.
        CHECK(n.normalized() == n);
    }
}

static void testPrefixAndOrder() {
    struct Row { const char* a; const char* b; bool prefix; };
    const Row rows[] = {
        { "a/b", "a/b", true },
        { "a/b", "a/b/c", true },
        { "a/b", "a/b/c/d", true },
        { "a/b", "a/bc", false },
        { "a/b", "a", false },
        { "a/b", "a/b!", false },
        { "", "a", true },
        { "", "", true },
        { "", "/a", false },
        { "/", "/a", true },
        { "/", "a", false },
        { "C:", "C:a", true },
        { "C:", "C:/a", false },
        { "C:/", "C:/a", true },
        { "C:/", "D:/a", false },
        { "a/", "a/b", false },   // 날것: "a/" 의 둘째 성분은 ""
        { "a/", "a//b", true },
        { "A/b", "a/b/c", false },   // 대소문자 구분
    };
    for (const Row& r : rows) { CHECK(Path(r.a).isPrefixOf(Path(r.b)) == r.prefix); }

    const char* order[] = { "", "a", "a/b", "a/b/c", "a/b!", "a/bc", "b", "/", "/a", "C:", "C:a", "C:/", "C:/a" };
    const size_t n = sizeof(order) / sizeof(order[0]);
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = 0; j < n; ++j) {
            const int c = Path(order[i]).compare(Path(order[j]));
            CHECK((i < j) == (c < 0) && (i == j) == (c == 0) && (i > j) == (c > 0));
        }
    }
    CHECK(Path("a/b") < Path("a/b/c") && Path("a/b/c") <= Path("a/b!") && Path("a/bc") > Path("a/b!") && Path("x") >= Path("x"));
    CHECK(Path("a/b") != Path("a/c") && Path("a\\b") == Path("a/b"));
}

/// 무작위 경로: 뿌리 넷 중 하나 + 성분 0~4 개(글자 a·b·!·. 와 빈 성분).
static Path randomPath(Rng& r) {
    String s;
    switch (r.below(5)) {
    case 0: s = "/"; break;
    case 1: s = "C:"; break;
    case 2: s = "C:/"; break;
    default: break;
    }
    const uint32_t comps = r.below(5);
    for (uint32_t i = 0; i < comps; ++i) {
        if (i > 0) { s.pushBack('/'); }
        const uint32_t len = r.below(4);
        for (uint32_t k = 0; k < len; ++k) { s.pushBack("ab!."[r.below(4)]); }
    }
    return Path(s.view());
}

static void testRandom() {
    Rng r(0xBA7Bu);
    for (int round = 0; round < 40; ++round) {
        Array<Path> ps;
        for (int i = 0; i < 300; ++i) { ps.pushBack(randomPath(r)); }
        // 전순서: 같음 = 글 같음, 반대칭, 추이(무작위 세 짝).
        for (int t = 0; t < 2000; ++t) {
            const Path& a = ps[r.below(uint32_t(ps.size()))];
            const Path& b = ps[r.below(uint32_t(ps.size()))];
            const Path& c = ps[r.below(uint32_t(ps.size()))];
            const int ab = a.compare(b);
            CHECK((ab == 0) == (a.view() == b.view()));
            CHECK(ab == -b.compare(a));
            if (ab <= 0 && b.compare(c) <= 0) { CHECK(a.compare(c) <= 0); }
            // 접두이면 앞(같거나 작음), 접두는 반대칭에 가깝게(서로 접두면 같음).
            if (a.isPrefixOf(b)) { CHECK(ab <= 0); }
            if (a.isPrefixOf(b) && b.isPrefixOf(a)) { CHECK(ab == 0); }
            // 정리한 것의 접두 관계는 부모 사슬과 맞음: 정리된 경로의 부모는 그 경로의 접두.
            const Path na = a.normalized();
            CHECK(na.parent().isPrefixOf(na));
        }
        // 정렬 뒤: 각 p 의 자손(p.isPrefixOf(q))은 p 의 첫 자리부터 한 범위.
        sort(ps.begin(), ps.end(), [](const Path& x, const Path& y) { return x.compare(y) < 0; });
        for (size_t i = 1; i < ps.size(); ++i) { CHECK(ps[i - 1].compare(ps[i]) <= 0); }
        for (size_t i = 0; i < ps.size(); ++i) {
            size_t first = i;
            while (first > 0 && ps[first - 1] == ps[i]) { --first; }
            size_t j = first;
            while (j < ps.size() && ps[i].isPrefixOf(ps[j])) { ++j; }
            for (size_t k = j; k < ps.size(); ++k) { CHECK(!ps[i].isPrefixOf(ps[k])); }
            for (size_t k = 0; k < first; ++k) { CHECK(!ps[i].isPrefixOf(ps[k])); }
            if (g_failed) { return; }
        }
    }
}

static void testHash() {
    HashMap<Path, int> m;
    m.tryEmplace(Path("a/b"), 1);
    m.tryEmplace(Path("a\\c"), 2);
    CHECK(m.size() == 2);
    const int* v = m.find(Path("a/c"));
    CHECK(v != nullptr && *v == 2);
    CHECK(m.find(Path("a/b/")) == nullptr);
    CHECK(Hash<Path>()(Path("x\\y")) == Hash<Path>()(Path("x/y")));
}

int main() {
    testConstruct();
    testRoot();
    testComponents();
    testParentAndNames();
    testJoin();
    testNormalized();
    testPrefixAndOrder();
    testRandom();
    testHash();
    std::printf("path: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
