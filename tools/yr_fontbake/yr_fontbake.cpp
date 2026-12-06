// yr_fontbake: 글꼴 굽는 도구(TTF·OTF·TTC → .yrfont). 형식은 src/font/yr_font_format.h, 읽기는 yr::Font(src/font/yr_font.h).
//
//   yr_fontbake <설정> -o <out.yrfont> [--header <out_yrfont.h> --symbol <이름>] [--depfile <out.d>]
//   yr_fontbake --info <file.yrfont>
//
// 설정 파일은 줄마다 `키 = 값` 입니다(UTF-8, 첫 글자가 # 인 줄과 빈 줄은 건너뜀). 키는 아래뿐이고 모르는 키는 실패입니다.
//   font     = <경로>          필수. 설정 파일 기준 상대 경로 가능. TTF·OTF(CFF 윤곽 포함)·TTC.
//   face     = <번호>          TTC 안의 글꼴 번호. 기본 0.
//   ranges   = <범위>, ...     코드 포인트 범위. 0x20-0x7E, U+AC00-U+D7A3, 12354 처럼. 여러 줄 가능(합집합).
//   chars    = <글자들>        UTF-8 글자 그대로(공백·탭은 건너뜀). 여러 줄 가능(합집합).
//   bitmap   = <크기> ...      비트맵 굽기의 1 em 픽셀 크기들(정수). 줄의 순서대로 굽기 번호가 붙습니다.
//   sdf      = <크기> ...      SDF 굽기의 1 em 픽셀 크기들(정수).
//   sdf_spread = <픽셀>        SDF 가 담는 경계 둘레 거리(= SDF 사각형 여백). 기본 6.
//   padding  = <픽셀>          비트맵 사각형 여백. 기본 1.
//   page_size = <픽셀>         아틀라스 페이지 최대 한 변(4 의 배수). 기본 1024. 마지막 쪽은 쓴 만큼(4 의 배수)으로 줄입니다.
//   encode   = uastc | etc1s | raw   페이지 꼴. 기본 uastc. raw 는 R8 그대로(FontPageEncoding::RAW).
//   quality  = <0~100>         basisu 품질(uastc 는 100 이면 RDO 없음). 기본 100.
//   effort   = <0~10>          basisu 노력. 기본 2.
//   mips     = on | off        페이지 밉 사슬. 기본 off.
//   vertical = on | off        세로쓰기(vhea·vmtx 지표 + GSUB `vert` 단일 치환). 켰는데 글꼴에 vhea·vmtx 가 없으면 실패. 기본 off.
//   kerning  = on | off        커닝 쌍. GPOS 에 `kern` 기능이 있으면 그 짝 조정(확장 조회 포함, 첫 글리프 XAdvance), 없으면 kern 표
//                              (stbtt 가 읽는 꼴). 기본 on.
//
// 글리프 번호는 구운 글리프의 번호입니다: 글꼴의 글리프 번호 오름차순으로 0 부터 셉니다(0 은 늘 .notdef).
// 같은 입력이면 같은 출력입니다(시각·경로·스레드 수가 결과에 들어가지 않음).
// 실패하면 산출물(.yrfont·헤더·depfile)을 지우고 1 로 끝납니다. 다시 굽는 판단은 빌드 시스템(CMake DEPFILE)만 합니다.

#define STB_RECT_PACK_IMPLEMENTATION
#include <stb_rect_pack.h>
#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>

#include <encoder/basisu_comp.h>
#include <transcoder/basisu_transcoder.h>

#include "yr_array.h"
#include "yr_algorithm.h"
#include "yr_map.h"
#include "yr_font_format.h"
#include "yr_string.h"
#include "yr_time.h"

#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <thread>

namespace fs = std::filesystem;

namespace yrfb {

    // TextureFormat::R8_UNORM 의 값(src/core/yr_gfx_resource.h). 도구는 엔진 그래픽스 헤더를 끌어오지 않습니다.
    // 값이 어긋나면 yr::Font 가 RAW 페이지를 CORRUPT 로 거절합니다.
    constexpr uint32_t TEXTURE_FORMAT_R8_UNORM = 5;

    enum class Encode { UASTC, ETC1S, RAW };

    struct StrikeSpec {
        yr::FontStrikeMode mode;
        uint32_t size;
    };

    struct Settings {
        fs::path font;
        uint32_t face = 0;
        yr::Array<yr::Pair<uint32_t, uint32_t>> ranges;
        yr::Array<StrikeSpec> strikes;
        uint32_t sdfSpread = 6;
        uint32_t padding = 1;
        uint32_t pageSize = 1024;
        Encode encode = Encode::UASTC;
        int quality = 100;
        int effort = 2;
        bool mips = false;
        bool vertical = false;
        bool kerning = true;
    };

    struct Args {
        yr::String input;
        yr::String output;
        yr::String header;
        yr::String symbol;
        yr::String depfile;
    };

    int usage() {
        std::fprintf(stderr,
                     "yr_fontbake <설정> -o <out.yrfont> [--header <h> --symbol <이름>] [--depfile <d>]\n"
                     "yr_fontbake --info <file.yrfont>\n");
        return 1;
    }

    bool parseArgs(int argc, char** argv, Args* a) {
        for(int i = 1; i < argc; ++i) {
            yr::String s = argv[i];
            auto next = [&](yr::String* v) {
                if(i + 1 >= argc) {
                    std::fprintf(stderr, "yr_fontbake: %s 뒤에 값이 없습니다.\n", s.cStr());
                    return false;
                }
                *v = argv[++i];
                return true;
            };
            if(s == "-o") { if(!next(&a->output)) { return false; } }
            else if(s == "--header") { if(!next(&a->header)) { return false; } }
            else if(s == "--symbol") { if(!next(&a->symbol)) { return false; } }
            else if(s == "--depfile") { if(!next(&a->depfile)) { return false; } }
            else if(!s.empty() && s[0] == '-') {
                std::fprintf(stderr, "yr_fontbake: 모르는 옵션 %s\n", s.cStr());
                return false;
            }
            else if(!a->input.empty()) {
                std::fprintf(stderr, "yr_fontbake: 설정은 하나만 받습니다(%s).\n", s.cStr());
                return false;
            }
            else { a->input = std::move(s); }
        }
        if(a->input.empty() || a->output.empty()) { return false; }
        if(a->header.empty() != a->symbol.empty()) {
            std::fprintf(stderr, "yr_fontbake: --header 와 --symbol 은 함께 줍니다.\n");
            return false;
        }
        return true;
    }

    bool readFile(const fs::path& p, yr::Array<uint8_t>* out) {
        std::ifstream f(p, std::ios::binary | std::ios::ate);
        if(!f) { return false; }
        const std::streamoff size = f.tellg();
        out->resize(size_t(size));
        f.seekg(0);
        return size == 0 || static_cast<bool>(f.read(reinterpret_cast<char*>(out->data()), size));
    }

    // ---------------------------------------------------------------- 설정 읽기

    yr::String trim(yr::StringView s) {
        size_t b = 0, e = s.size();
        while(b < e && (s[b] == ' ' || s[b] == '\t' || s[b] == '\r')) { ++b; }
        while(e > b && (s[e - 1] == ' ' || s[e - 1] == '\t' || s[e - 1] == '\r')) { --e; }
        return yr::String(s.substr(b, e - b));
    }

    bool parseUint(yr::StringView t, uint32_t* out) {
        yr::String s = trim(t);
        int base = 10;
        if(s.size() > 2 && (s.startsWith("0x") || s.startsWith("0X"))) { s = s.substr(2); base = 16; }
        else if(s.size() > 2 && (s.startsWith("U+") || s.startsWith("u+"))) { s = s.substr(2); base = 16; }
        if(s.empty() || s.size() > 10) { return false; }
        uint64_t v = 0;
        for(char c : s) {
            int d;
            if(c >= '0' && c <= '9') { d = c - '0'; }
            else if(base == 16 && c >= 'a' && c <= 'f') { d = c - 'a' + 10; }
            else if(base == 16 && c >= 'A' && c <= 'F') { d = c - 'A' + 10; }
            else { return false; }
            v = v * uint64_t(base) + uint64_t(d);
        }
        if(v > 0xFFFFFFFFull) { return false; }
        *out = uint32_t(v);
        return true;
    }

    // UTF-8 → 코드 포인트. 잘못된 바이트 열이면 false.
    bool decodeUtf8(yr::StringView s, yr::Array<uint32_t>* out) {
        for(size_t i = 0; i < s.size();) {
            const uint8_t c = uint8_t(s[i]);
            uint32_t cp, n;
            if(c < 0x80) { cp = c; n = 0; }
            else if((c & 0xE0) == 0xC0) { cp = c & 0x1F; n = 1; }
            else if((c & 0xF0) == 0xE0) { cp = c & 0x0F; n = 2; }
            else if((c & 0xF8) == 0xF0) { cp = c & 0x07; n = 3; }
            else { return false; }
            if(i + n >= s.size()) { return false; }   // 이어지는 바이트가 모자람
            for(uint32_t k = 1; k <= n; ++k) {
                const uint8_t d = uint8_t(s[i + k]);
                if((d & 0xC0) != 0x80) { return false; }
                cp = (cp << 6) | (d & 0x3F);
            }
            static const uint32_t MIN[4] = { 0, 0x80, 0x800, 0x10000 };
            if(cp < MIN[n] || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) { return false; }
            out->pushBack(cp);
            i += n + 1;
        }
        return true;
    }

    bool parseSettings(const yr::String& path, Settings* st, yr::Array<uint32_t>* codepoints) {
        yr::Array<uint8_t> bytes;
        if(!readFile(path.cStr(), &bytes)) {
            std::fprintf(stderr, "%s: 읽을 수 없습니다.\n", path.cStr());
            return false;
        }
        std::string text(bytes.begin(), bytes.end());
        if(text.size() >= 3 && text.compare(0, 3, "\xEF\xBB\xBF") == 0) { text = text.substr(3); }
        yr::Set<yr::String> seen;
        std::istringstream in(text);
        std::string line;
        int lineNo = 0;
        auto fail = [&](const char* what) {
            std::fprintf(stderr, "%s:%d: %s\n", path.cStr(), lineNo, what);
            return false;
        };
        auto onOff = [&](yr::StringView v, bool* out) {
            if(v == "on") { *out = true; return true; }
            if(v == "off") { *out = false; return true; }
            return fail("on 또는 off 여야 합니다.");
        };
        while(std::getline(in, line)) {
            ++lineNo;
            const yr::String t = trim(yr::StringView(line.data(), line.size()));
            if(t.empty() || t[0] == '#') { continue; }
            const size_t eq = t.find('=');
            if(eq == yr::String::NPOS) { return fail("`키 = 값` 꼴이 아닙니다."); }
            const yr::String key = trim(t.substr(0, eq));
            const yr::String val = trim(t.substr(eq + 1));
            const bool repeatable = key == "ranges" || key == "chars" || key == "bitmap" || key == "sdf";
            if(!repeatable && !seen.insert(key.clone())) { return fail("같은 키가 두 번 나옵니다."); }
            if(key == "font") {
                if(val.empty()) { return fail("경로가 비었습니다."); }
                st->font = fs::u8path(val.cStr());
                if(st->font.is_relative()) { st->font = fs::u8path(path.cStr()).parent_path() / st->font; }
            }
            else if(key == "face") { if(!parseUint(val, &st->face)) { return fail("숫자가 아닙니다."); } }
            else if(key == "ranges") {
                std::istringstream items(std::string(val.data(), val.size()));
                std::string piece;
                bool any = false;
                while(std::getline(items, piece, ',')) {
                    const yr::String item = trim(yr::StringView(piece.data(), piece.size()));
                    if(item.empty()) { continue; }
                    const size_t dash = item.find('-');
                    uint32_t a = 0, b = 0;
                    if(dash == yr::String::NPOS) {
                        if(!parseUint(item, &a)) { return fail("범위를 읽을 수 없습니다."); }
                        b = a;
                    }
                    else if(!parseUint(item.substr(0, dash), &a) || !parseUint(item.substr(dash + 1), &b)) { return fail("범위를 읽을 수 없습니다."); }
                    if(a > b || b > 0x10FFFF) { return fail("범위가 거꾸로이거나 0x10FFFF 를 넘습니다."); }
                    st->ranges.pushBack({ a, b });
                    any = true;
                }
                if(!any) { return fail("범위가 비었습니다."); }
            }
            else if(key == "chars") {
                // 값은 = 뒤 그대로(앞뒤 공백만 뺌). 공백·탭은 건너뜁니다.
                yr::Array<uint32_t> cps;
                if(!decodeUtf8(val, &cps)) { return fail("UTF-8 이 아닙니다."); }
                for(uint32_t cp : cps) { if(cp != ' ' && cp != '\t') { codepoints->pushBack(cp); } }
            }
            else if(key == "bitmap" || key == "sdf") {
                yr::String v = val.clone();
                for(char& c : v) { if(c == ',') { c = ' '; } }
                std::istringstream items(std::string(v.data(), v.size()));
                std::string item;
                bool any = false;
                while(items >> item) {
                    uint32_t size;
                    if(!parseUint(yr::StringView(item.data(), item.size()), &size) || size == 0 || size > 4096) { return fail("크기는 1~4096 의 정수입니다."); }
                    st->strikes.pushBack({ key == "bitmap" ? yr::FontStrikeMode::BITMAP : yr::FontStrikeMode::SDF, size });
                    any = true;
                }
                if(!any) { return fail("크기가 비었습니다."); }
            }
            else if(key == "sdf_spread") { if(!parseUint(val, &st->sdfSpread) || st->sdfSpread == 0 || st->sdfSpread > 64) { return fail("1~64 여야 합니다."); } }
            else if(key == "padding") { if(!parseUint(val, &st->padding) || st->padding > 64) { return fail("0~64 여야 합니다."); } }
            else if(key == "page_size") {
                if(!parseUint(val, &st->pageSize) || st->pageSize < 4 || st->pageSize > 16384 || st->pageSize % 4) { return fail("4~16384 의 4 의 배수여야 합니다."); }
            }
            else if(key == "encode") {
                if(val == "uastc") { st->encode = Encode::UASTC; }
                else if(val == "etc1s") { st->encode = Encode::ETC1S; }
                else if(val == "raw") { st->encode = Encode::RAW; }
                else { return fail("uastc·etc1s·raw 중 하나여야 합니다."); }
            }
            else if(key == "quality") { uint32_t q; if(!parseUint(val, &q) || q > 100) { return fail("0~100 이어야 합니다."); } st->quality = int(q); }
            else if(key == "effort") { uint32_t e; if(!parseUint(val, &e) || e > 10) { return fail("0~10 이어야 합니다."); } st->effort = int(e); }
            else if(key == "mips") { if(!onOff(val, &st->mips)) { return false; } }
            else if(key == "vertical") { if(!onOff(val, &st->vertical)) { return false; } }
            else if(key == "kerning") { if(!onOff(val, &st->kerning)) { return false; } }
            else { return fail("모르는 키입니다."); }
        }
        if(st->font.empty()) { std::fprintf(stderr, "%s: font 가 없습니다.\n", path.cStr()); return false; }
        if(st->ranges.empty() && codepoints->empty()) { std::fprintf(stderr, "%s: ranges·chars 가 없습니다.\n", path.cStr()); return false; }
        if(st->strikes.empty()) { std::fprintf(stderr, "%s: bitmap·sdf 굽기가 없습니다.\n", path.cStr()); return false; }
        for(const auto& r : st->ranges) {
            for(uint64_t cp = r.first; cp <= r.second; ++cp) { codepoints->pushBack(uint32_t(cp)); }
        }
        yr::sort(codepoints->begin(), codepoints->end());
        codepoints->erase(yr::unique(codepoints->begin(), codepoints->end()), codepoints->end());
        return true;
    }

    // ---------------------------------------------------------------- 글꼴 표(경계 검사하며 읽음)

    struct Bytes {
        const uint8_t* p = nullptr;
        size_t n = 0;
        bool ok = true;
        uint16_t u16(size_t o) { if(o + 2 > n) { ok = false; return 0; } return uint16_t((p[o] << 8) | p[o + 1]); }
        int16_t i16(size_t o) { return int16_t(u16(o)); }
        uint32_t u32(size_t o) { if(o + 4 > n) { ok = false; return 0; } return (uint32_t(p[o]) << 24) | (uint32_t(p[o + 1]) << 16) | (uint32_t(p[o + 2]) << 8) | p[o + 3]; }
    };

    // 글꼴 면 안의 표 자리(파일 처음 기준)와 길이. 없으면 false.
    bool findTable(const yr::Array<uint8_t>& file, uint32_t faceOffset, const char* tag, size_t* offset, size_t* length) {
        Bytes b{ file.data(), file.size() };
        const uint16_t count = b.u16(faceOffset + 4);
        for(uint32_t i = 0; i < count; ++i) {
            const size_t rec = faceOffset + 12 + size_t(i) * 16;
            if(rec + 16 > file.size()) { return false; }
            if(std::memcmp(file.data() + rec, tag, 4) == 0) {
                const uint32_t o = b.u32(rec + 8), l = b.u32(rec + 12);
                if(!b.ok || uint64_t(o) + l > file.size()) { return false; }
                *offset = o;
                *length = l;
                return true;
            }
        }
        return false;
    }

    // 커버리지 표에서 글리프의 번호, 없으면 −1.
    int coverageIndex(Bytes& t, size_t cov, uint32_t glyph) {
        const uint16_t format = t.u16(cov);
        if(format == 1) {
            const uint16_t count = t.u16(cov + 2);
            int lo = 0, hi = int(count) - 1;
            while(lo <= hi && t.ok) {
                const int m = (lo + hi) / 2;
                const uint16_t g = t.u16(cov + 4 + size_t(m) * 2);
                if(glyph < g) { hi = m - 1; } else if(glyph > g) { lo = m + 1; } else { return m; }
            }
        }
        else if(format == 2) {
            const uint16_t count = t.u16(cov + 2);
            int lo = 0, hi = int(count) - 1;
            while(lo <= hi && t.ok) {
                const int m = (lo + hi) / 2;
                const size_t r = cov + 4 + size_t(m) * 6;
                const uint16_t s = t.u16(r), e = t.u16(r + 2);
                if(glyph < s) { hi = m - 1; } else if(glyph > e) { lo = m + 1; } else { return int(t.u16(r + 4) + (glyph - s)); }
            }
        }
        return -1;
    }

    // GSUB 의 `vert` 기능이 가리키는 조회(단일 치환, 확장 조회 안의 단일 치환 포함)를 조회 번호 순서로 글리프에 차례로 겁니다.
    // 다른 꼴의 조회는 건너뜁니다(세로 대체는 단일 치환뿐이라는 결정, spec-10 Q4). 표가 깨졌으면 false.
    bool readVert(const yr::Array<uint8_t>& file, uint32_t faceOffset, const yr::Set<uint32_t>& glyphs, yr::Map<uint32_t, uint32_t>* out) {
        size_t gsub, len;
        if(!findTable(file, faceOffset, "GSUB", &gsub, &len)) { return true; }
        Bytes t{ file.data() + gsub, len };
        if(t.u16(0) != 1) { return true; }
        const size_t featureList = t.u16(6), lookupList = t.u16(8);
        yr::Set<uint32_t> lookups;
        const uint16_t featureCount = t.u16(featureList);
        for(uint32_t i = 0; i < featureCount; ++i) {
            const size_t rec = featureList + 2 + size_t(i) * 6;
            if(rec + 6 > len) { return false; }
            if(std::memcmp(t.p + rec, "vert", 4) != 0) { continue; }
            const size_t feature = featureList + t.u16(rec + 4);
            const uint16_t n = t.u16(feature + 2);
            for(uint32_t k = 0; k < n; ++k) { lookups.insert(t.u16(feature + 4 + size_t(k) * 2)); }
        }
        const uint16_t lookupCount = t.u16(lookupList);
        for(uint32_t g : glyphs) {
            uint32_t cur = g;
            for(uint32_t li : lookups) {
                if(li >= lookupCount) { return false; }
                const size_t lookup = lookupList + t.u16(lookupList + 2 + size_t(li) * 2);
                const uint16_t type = t.u16(lookup);
                const uint16_t subCount = t.u16(lookup + 4);
                for(uint32_t s = 0; s < subCount; ++s) {
                    size_t sub = lookup + t.u16(lookup + 6 + size_t(s) * 2);
                    uint16_t subType = type;
                    if(type == 7) {   // 확장 조회: format 1, 실제 꼴, 32비트 자리(이 부표 기준)
                        if(t.u16(sub) != 1) { continue; }
                        subType = t.u16(sub + 2);
                        sub = sub + t.u32(sub + 4);
                    }
                    if(subType != 1) { continue; }
                    const uint16_t format = t.u16(sub);
                    const int ci = coverageIndex(t, sub + t.u16(sub + 2), cur);
                    if(ci < 0) { continue; }
                    if(format == 1) { cur = uint16_t(cur + uint16_t(t.i16(sub + 4))); }
                    else if(format == 2) {
                        if(uint32_t(ci) >= t.u16(sub + 4)) { return false; }
                        cur = t.u16(sub + 6 + size_t(ci) * 2);
                    }
                    else { continue; }
                    break;   // 한 조회 안에서는 처음 맞은 부표 하나만
                }
                if(!t.ok) { return false; }
            }
            if(cur != g) { (*out)[g] = cur; }
        }
        return t.ok;
    }

    struct Vertical {
        int ascent = 0, descent = 0, lineGap = 0;
        yr::Array<yr::Pair<uint16_t, int16_t>> metrics;   // 글꼴 글리프 번호마다 (전진폭, 위 여백)
    };

    // vhea·vmtx. 둘 중 하나라도 없거나 깨졌으면 false.
    bool readVertical(const yr::Array<uint8_t>& file, uint32_t faceOffset, uint32_t numGlyphs, Vertical* v) {
        size_t vhea, vheaLen, vmtx, vmtxLen;
        if(!findTable(file, faceOffset, "vhea", &vhea, &vheaLen) || !findTable(file, faceOffset, "vmtx", &vmtx, &vmtxLen)) { return false; }
        Bytes h{ file.data() + vhea, vheaLen };
        v->ascent = h.i16(4);
        v->descent = h.i16(6);
        v->lineGap = h.i16(8);
        const uint16_t longCount = h.u16(34);
        if(!h.ok || longCount == 0) { return false; }
        Bytes m{ file.data() + vmtx, vmtxLen };
        v->metrics.resize(numGlyphs);
        for(uint32_t g = 0; g < numGlyphs; ++g) {
            if(g < longCount) { v->metrics[g] = { m.u16(size_t(g) * 4), m.i16(size_t(g) * 4 + 2) }; }
            else { v->metrics[g] = { m.u16(size_t(longCount - 1) * 4), m.i16(size_t(longCount) * 4 + size_t(g - longCount) * 2) }; }
        }
        return m.ok;
    }

    // ---------------------------------------------------------------- 굽기

    // 0 ~ count−1 을 여러 스레드로. 결과는 일의 번호 자리에만 쓰므로 스레드 수와 무관합니다.
    template<class F> void parallelFor(uint32_t count, F&& f) {
        const uint32_t threads = yr::max(1u, yr::min(count, std::thread::hardware_concurrency()));
        std::atomic<uint32_t> next{ 0 };
        yr::Array<std::thread> pool;
        for(uint32_t t = 0; t < threads; ++t) {
            pool.emplaceBack([&] {
                for(uint32_t i = next++; i < count; i = next++) { f(i); }
            });
        }
        for(std::thread& th : pool) { th.join(); }
    }

    struct GlyphImage {
        int width = 0, height = 0;   // 여백 포함
        int offsetX = 0, offsetY = 0;
        yr::Array<uint8_t> pixels;  // width × height, 비었으면 그릴 것 없음
    };

    struct BakedPage {
        yr::FontPage page{};
        yr::Array<uint8_t> data;
    };

    bool fitsI16(int v) { return v >= -32768 && v <= 32767; }

    bool encodePage(const Settings& st, const yr::Array<uint8_t>& r8, uint32_t w, uint32_t h, BakedPage* out) {
        if(st.encode == Encode::RAW) {
            out->page.encoding = yr::FontPageEncoding::RAW;
            out->page.format = TEXTURE_FORMAT_R8_UNORM;
            out->page.width = w;
            out->page.height = h;
            out->data = r8.clone();
            uint32_t levels = 1;
            if(st.mips) {   // 2×2 상자 거르기(가장자리는 있는 텍셀만)
                yr::Array<uint8_t> cur = r8.clone();
                uint32_t cw = w, ch = h;
                while(cw > 1 || ch > 1) {
                    const uint32_t nw = yr::max(1u, cw / 2), nh = yr::max(1u, ch / 2);
                    yr::Array<uint8_t> nxt(size_t(nw) * nh);
                    for(uint32_t y = 0; y < nh; ++y) {
                        for(uint32_t x = 0; x < nw; ++x) {
                            uint32_t sum = 0, n = 0;
                            for(uint32_t dy = 0; dy < 2; ++dy) {
                                for(uint32_t dx = 0; dx < 2; ++dx) {
                                    const uint32_t sx = x * 2 + dx, sy = y * 2 + dy;
                                    if(sx < cw && sy < ch) { sum += cur[size_t(sy) * cw + sx]; ++n; }
                                }
                            }
                            nxt[size_t(y) * nw + x] = uint8_t((sum + n / 2) / n);
                        }
                    }
                    out->data.insert(out->data.end(), nxt.begin(), nxt.end());
                    cur.swap(nxt);
                    cw = nw;
                    ch = nh;
                    ++levels;
                }
            }
            out->page.mipLevels = levels;
            return true;
        }
        yr::Array<uint8_t> rgba(size_t(w) * h * 4);
        for(size_t i = 0; i < r8.size(); ++i) {
            rgba[i * 4] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = r8[i];
            rgba[i * 4 + 3] = 255;
        }
        const basist::basis_tex_format mode = st.encode == Encode::ETC1S ? basist::basis_tex_format::cETC1S : basist::basis_tex_format::cUASTC_LDR_4x4;
        const uint32_t flags = basisu::cFlagThreaded | (st.mips ? basisu::cFlagGenMipsClamp : 0u);
        size_t size = 0;
        void* p = basisu::basis_compress2(mode, rgba.data(), w, h, w, flags, st.quality, st.effort, &size);
        if(!p) {
            std::fprintf(stderr, "yr_fontbake: basisu 인코딩에 실패했습니다(%ux%u).\n", w, h);
            return false;
        }
        out->data.assign(static_cast<const uint8_t*>(p), size);
        basisu::basis_free_data(p);
        basist::basisu_transcoder t;
        basist::basisu_image_info info;
        if(!t.get_image_info(out->data.data(), uint32_t(out->data.size()), info, 0) || info.m_orig_width != w || info.m_orig_height != h) {
            std::fprintf(stderr, "yr_fontbake: basisu 출력을 다시 읽지 못했습니다.\n");
            return false;
        }
        out->page.encoding = yr::FontPageEncoding::BASIS;
        out->page.format = 0;
        out->page.width = w;
        out->page.height = h;
        out->page.mipLevels = info.m_total_levels;
        return true;
    }

    template<class T> void put(yr::Array<uint8_t>& o, const yr::Array<T>& v) {
        const uint8_t* p = reinterpret_cast<const uint8_t*>(v.data());
        o.insert(o.end(), p, p + v.size() * sizeof(T));
    }

    bool bake(const Args& args, yr::Array<uint8_t>* fileOut, yr::Array<yr::String>* deps) {
        const auto t0 = yr::TimePoint::now();
        Settings st;
        yr::Array<uint32_t> codepoints;
        if(!parseSettings(args.input, &st, &codepoints)) { return false; }
        deps->pushBack(fs::absolute(fs::u8path(args.input.cStr())).generic_u8string().c_str());
        deps->pushBack(fs::absolute(st.font).generic_u8string().c_str());
        yr::Array<uint8_t> file;
        if(!readFile(st.font, &file) || file.empty()) {
            std::fprintf(stderr, "%s: 글꼴을 읽을 수 없습니다.\n", st.font.u8string().c_str());
            return false;
        }
        const int faces = stbtt_GetNumberOfFonts(file.data());
        if(faces <= 0 || st.face >= uint32_t(faces)) {
            std::fprintf(stderr, "%s: 글꼴 면 %u 이 없습니다(면 %d 개).\n", st.font.u8string().c_str(), st.face, faces);
            return false;
        }
        const int faceOffset = stbtt_GetFontOffsetForIndex(file.data(), int(st.face));
        stbtt_fontinfo info;
        if(faceOffset < 0 || !stbtt_InitFont(&info, file.data(), faceOffset)) {
            std::fprintf(stderr, "%s: 글꼴을 열 수 없습니다.\n", st.font.u8string().c_str());
            return false;
        }

        // 글리프 모으기: .notdef + 코드 포인트의 글리프 + (세로) 그 대체 글리프.
        yr::Set<uint32_t> fontGlyphs;
        fontGlyphs.insert(0u);
        yr::Array<yr::Pair<uint32_t, uint32_t>> cpFont;   // (코드 포인트, 글꼴 글리프)
        yr::Array<uint32_t> missing;
        for(uint32_t cp : codepoints) {
            const int g = stbtt_FindGlyphIndex(&info, int(cp));
            if(g <= 0) { missing.pushBack(cp); continue; }
            cpFont.pushBack({ cp, uint32_t(g) });
            fontGlyphs.insert(uint32_t(g));
        }
        if(cpFont.empty()) {
            std::fprintf(stderr, "%s: 고른 코드 포인트가 글꼴에 하나도 없습니다.\n", args.input.cStr());
            return false;
        }
        Vertical vert;
        yr::Map<uint32_t, uint32_t> vertSubs;
        if(st.vertical) {
            if(!readVertical(file, uint32_t(faceOffset), uint32_t(info.numGlyphs), &vert)) {
                std::fprintf(stderr, "%s: vertical = on 인데 vhea·vmtx 가 없거나 깨졌습니다.\n", st.font.u8string().c_str());
                return false;
            }
            const yr::Set<uint32_t> base = fontGlyphs.clone();
            if(!readVert(file, uint32_t(faceOffset), base, &vertSubs)) {
                std::fprintf(stderr, "%s: GSUB 가 깨졌습니다.\n", st.font.u8string().c_str());
                return false;
            }
            for(const auto& s : vertSubs) {
                if(s.second >= uint32_t(info.numGlyphs)) {
                    std::fprintf(stderr, "%s: GSUB vert 가 없는 글리프 %u 를 가리킵니다.\n", st.font.u8string().c_str(), s.second);
                    return false;
                }
                fontGlyphs.insert(s.second);
            }
        }
        yr::Array<uint32_t> glyphs;   // 구운 번호 → 글꼴 번호
        glyphs.reserve(fontGlyphs.size());
        for(const uint32_t fg : fontGlyphs) { glyphs.pushBack(fg); }
        if(glyphs.size() > 0x10000) {
            std::fprintf(stderr, "%s: 글리프가 65536 개를 넘습니다(%zu).\n", args.input.cStr(), glyphs.size());
            return false;
        }
        yr::Map<uint32_t, uint32_t> compact;
        for(uint32_t i = 0; i < glyphs.size(); ++i) { compact[glyphs[i]] = i; }
        const uint32_t glyphCount = uint32_t(glyphs.size());

        // 지표
        yr::FontFileHeader h{};
        h.magic = yr::FONT_FILE_MAGIC;
        h.version = yr::FONT_FILE_VERSION;
        h.flags = st.vertical ? yr::FONT_FLAG_VERTICAL : 0u;
        {
            Bytes b{ file.data(), file.size() };
            size_t head, headLen;
            if(!findTable(file, uint32_t(faceOffset), "head", &head, &headLen)) { return false; }
            h.unitsPerEm = b.u16(head + 18);
            if(!b.ok || h.unitsPerEm <= 0) {
                std::fprintf(stderr, "%s: head 의 unitsPerEm 이 0 입니다.\n", st.font.u8string().c_str());
                return false;
            }
        }
        int asc, desc, gap;
        stbtt_GetFontVMetrics(&info, &asc, &desc, &gap);
        h.ascent = asc;
        h.descent = desc;
        h.lineGap = gap;
        if(st.vertical) {
            h.verticalAscent = vert.ascent;
            h.verticalDescent = vert.descent;
            h.verticalLineGap = vert.lineGap;
        }
        yr::Array<yr::FontGlyph> glyphTable(glyphCount);
        for(uint32_t i = 0; i < glyphCount; ++i) {
            int adv, lsb;
            stbtt_GetGlyphHMetrics(&info, int(glyphs[i]), &adv, &lsb);
            int vadv = 0, tsb = 0;
            if(st.vertical) {
                vadv = vert.metrics[glyphs[i]].first;
                tsb = vert.metrics[glyphs[i]].second;
            }
            if(!fitsI16(adv) || !fitsI16(lsb) || !fitsI16(vadv) || !fitsI16(tsb)) {
                std::fprintf(stderr, "%s: 글리프 %u 의 지표가 16비트를 넘습니다.\n", st.font.u8string().c_str(), glyphs[i]);
                return false;
            }
            glyphTable[i] = { int16_t(adv), int16_t(lsb), int16_t(vadv), int16_t(tsb) };
        }
        yr::Array<yr::FontCodepoint> cpTable;
        for(const auto& c : cpFont) { cpTable.pushBack({ c.first, compact[c.second] }); }
        yr::Array<yr::FontSubstitution> subTable;
        for(const auto& s : vertSubs) { subTable.pushBack({ compact[s.first], compact[s.second] }); }
        yr::sort(subTable.begin(), subTable.end(), [](const yr::FontSubstitution& a, const yr::FontSubstitution& b) { return a.from < b.from; });

        // 커닝: 구운 글리프의 모든 쌍. 어느 표를 쓸지는 셰이핑 엔진의 규칙을 따릅니다.
        //   GPOS 에 `kern` 기능이 있으면: 그 기능의 조회 중 짝 조정(type 2, 확장 조회 type 9 안의 것 포함)을 직접 읽습니다.
        //     조회 번호 순서로 값을 더하고, 한 조회 안에서는 처음 맞은 부표 하나만 씁니다(format 1 은 쌍이 있을 때, format 2 는 두 분류가
        //     범위 안일 때 맞음). 값은 첫 글리프의 XAdvance 뿐입니다(가로 커닝, 자리 옮김·둘째 글리프 값은 담지 않음).
        //   없으면: kern 표(stbtt 의 kern 읽기 = 첫 부표, 가로, format 0).
        // stbtt_GetGlyphKernAdvance 를 쓰지 않는 까닭: GPOS 표가 있기만 하면 kern 표를 보지 않고(맑은 고딕 0쌍), GPOS 는 확장 조회를
        // 읽지 않아 CJK 글꼴(유 고딕 등)의 커닝을 놓칩니다.
        yr::Array<yr::FontKerning> kernTable;
        size_t gpos = 0, gposLen = 0;
        yr::Array<yr::Array<size_t>> pairLookups;   // 조회마다 짝 조정 부표 자리(GPOS 기준)
        bool gposKern = false;
        if(findTable(file, uint32_t(faceOffset), "GPOS", &gpos, &gposLen)) {
            Bytes t{ file.data() + gpos, gposLen };
            if(t.u16(0) == 1) {
                const size_t featureList = t.u16(6), lookupList = t.u16(8);
                yr::Set<uint32_t> lookups;
                const uint16_t count = t.u16(featureList);
                for(uint32_t i = 0; i < count && t.ok; ++i) {
                    const size_t rec = featureList + 2 + size_t(i) * 6;
                    if(rec + 6 > gposLen) { t.ok = false; break; }
                    if(std::memcmp(t.p + rec, "kern", 4) != 0) { continue; }
                    gposKern = true;
                    const size_t feature = featureList + t.u16(rec + 4);
                    const uint16_t n = t.u16(feature + 2);
                    for(uint32_t k = 0; k < n; ++k) { lookups.insert(t.u16(feature + 4 + size_t(k) * 2)); }
                }
                const uint16_t lookupCount = t.u16(lookupList);
                for(uint32_t li : lookups) {
                    if(li >= lookupCount) { t.ok = false; break; }
                    const size_t lookup = lookupList + t.u16(lookupList + 2 + size_t(li) * 2);
                    const uint16_t type = t.u16(lookup);
                    const uint16_t subCount = t.u16(lookup + 4);
                    yr::Array<size_t> subs;
                    for(uint32_t s = 0; s < subCount; ++s) {
                        size_t sub = lookup + t.u16(lookup + 6 + size_t(s) * 2);
                        uint16_t subType = type;
                        if(type == 9) {   // 확장 조회: format 1, 실제 꼴, 32비트 자리(이 부표 기준)
                            if(t.u16(sub) != 1) { continue; }
                            subType = t.u16(sub + 2);
                            sub = sub + t.u32(sub + 4);
                        }
                        if(subType == 2 && (t.u16(sub) == 1 || t.u16(sub) == 2)) { subs.pushBack(sub); }
                    }
                    if(!subs.empty()) { pairLookups.pushBack(std::move(subs)); }
                }
            }
            if(!t.ok) {
                std::fprintf(stderr, "%s: GPOS 가 깨졌습니다.\n", st.font.u8string().c_str());
                return false;
            }
        }
        if(st.kerning && (gposKern || info.kern)) {
            yr::Array<yr::Array<yr::FontKerning>> rows(glyphCount);
            std::atomic<bool> broken{ false };
            parallelFor(glyphCount, [&](uint32_t a) {
                if(!gposKern) {
                    for(uint32_t b = 0; b < glyphCount; ++b) {
                        const int v = stbtt__GetGlyphKernInfoAdvance(&info, int(glyphs[a]), int(glyphs[b]));
                        if(v) { rows[a].pushBack({ (a << 16) | b, v }); }
                    }
                    return;
                }
                Bytes t{ file.data() + gpos, gposLen };
                const uint32_t ga = glyphs[a];
                // 값 레코드의 바이트 수와 그 안의 XAdvance 자리(XPlacement·YPlacement 뒤).
                auto recordSize = [](uint16_t vf) { uint32_t n = 0; for(uint16_t m = vf; m; m &= uint16_t(m - 1)) { ++n; } return n * 2; };
                auto xAdvanceAt = [](uint16_t vf) { return ((vf & 1) ? 2u : 0u) + ((vf & 2) ? 2u : 0u); };
                auto classOf = [&](size_t cd, uint32_t g) -> uint32_t {
                    const uint16_t format = t.u16(cd);
                    if(format == 1) {
                        const uint16_t start = t.u16(cd + 2), n = t.u16(cd + 4);
                        return g >= start && g < uint32_t(start) + n ? t.u16(cd + 6 + size_t(g - start) * 2) : 0u;
                    }
                    if(format == 2) {
                        int lo = 0, hi = int(t.u16(cd + 2)) - 1;
                        while(lo <= hi && t.ok) {
                            const int m = (lo + hi) / 2;
                            const size_t r = cd + 4 + size_t(m) * 6;
                            if(g < t.u16(r)) { hi = m - 1; } else if(g > t.u16(r + 2)) { lo = m + 1; } else { return t.u16(r + 4); }
                        }
                    }
                    return 0u;
                };
                // 이 첫 글리프를 덮는 (조회, 부표, 커버리지 번호)만 미리 골라 둡니다.
                struct Hit { uint32_t lookup; size_t sub; int coverage; };
                yr::Array<Hit> hits;
                for(uint32_t l = 0; l < pairLookups.size(); ++l) {
                    for(size_t sub : pairLookups[l]) {
                        const int ci = coverageIndex(t, sub + t.u16(sub + 2), ga);
                        if(ci >= 0) { hits.pushBack({ l, sub, ci }); }
                    }
                }
                if(hits.empty()) { return; }
                for(uint32_t b = 0; b < glyphCount; ++b) {
                    const uint32_t gb = glyphs[b];
                    int value = 0;
                    uint32_t doneLookup = 0xFFFFFFFFu;
                    for(const Hit& h : hits) {
                        if(h.lookup == doneLookup) { continue; }   // 이 조회는 이미 앞 부표가 맞음
                        const size_t sub = h.sub;
                        const uint16_t format = t.u16(sub), vf1 = t.u16(sub + 4), vf2 = t.u16(sub + 6);
                        const uint32_t size1 = recordSize(vf1), size2 = recordSize(vf2);
                        bool applied = false;
                        size_t record = 0;
                        if(format == 1) {
                            if(uint32_t(h.coverage) >= t.u16(sub + 8)) { t.ok = false; break; }
                            const size_t set = sub + t.u16(sub + 10 + size_t(h.coverage) * 2);
                            const uint32_t stride = 2 + size1 + size2;
                            int lo = 0, hi = int(t.u16(set)) - 1;
                            while(lo <= hi && t.ok) {
                                const int m = (lo + hi) / 2;
                                const size_t r = set + 2 + size_t(m) * stride;
                                const uint16_t second = t.u16(r);
                                if(gb < second) { hi = m - 1; } else if(gb > second) { lo = m + 1; } else { record = r + 2; applied = true; break; }
                            }
                        }
                        else {
                            const uint32_t c1 = classOf(sub + t.u16(sub + 8), ga), c2 = classOf(sub + t.u16(sub + 10), gb);
                            const uint16_t n1 = t.u16(sub + 12), n2 = t.u16(sub + 14);
                            if(c1 < n1 && c2 < n2) {
                                record = sub + 16 + (size_t(c1) * n2 + c2) * (size1 + size2);
                                applied = true;
                            }
                        }
                        if(!applied) { continue; }
                        if(vf1 & 4) { value += t.i16(record + xAdvanceAt(vf1)); }
                        doneLookup = h.lookup;
                    }
                    if(!t.ok) { broken = true; return; }
                    if(value) { rows[a].pushBack({ (a << 16) | b, value }); }
                }
            });
            if(broken) {
                std::fprintf(stderr, "%s: GPOS 짝 조정 표가 깨졌습니다.\n", st.font.u8string().c_str());
                return false;
            }
            for(const auto& r : rows) { kernTable.insert(kernTable.end(), r.begin(), r.end()); }
        }

        // 굽기마다 래스터 → 채우기 → 페이지
        yr::Array<yr::FontStrike> strikeTable;
        yr::Array<yr::FontGlyphRect> rectTable;
        yr::Array<BakedPage> pages;
        for(const StrikeSpec& spec : st.strikes) {
            const float scale = stbtt_ScaleForMappingEmToPixels(&info, float(spec.size));
            const bool sdf = spec.mode == yr::FontStrikeMode::SDF;
            const int pad = int(sdf ? st.sdfSpread : st.padding);
            const float pixelDistScale = 127.0f / float(st.sdfSpread);
            yr::Array<GlyphImage> images(glyphCount);
            parallelFor(glyphCount, [&](uint32_t i) {
                const int g = int(glyphs[i]);
                GlyphImage& im = images[i];
                if(stbtt_IsGlyphEmpty(&info, g)) { return; }
                if(sdf) {
                    // stb_truetype 1.26 의 GetGlyphSDF 는 3차 곡선(CFF 윤곽 — OTF)을 거리·감김 모두에서 건너뛰어 윤곽이 빠집니다(Noto Sans KR OTF 가
                    // 깨져 나옴, 2026-12-06). 3차가 있는 글리프는 여기서 같은 상자·같은 값 꼴(onedge 128 + 거리 × pixelDistScale, 밖은 음)로 직접 만듭니다:
                    // 곡선을 픽셀 공간 선분으로 펴고(오차 0.02 px 안), 거리 = 가장 가까운 선분, 안쪽 = 0 아닌 감김(픽셀 가운데에서 +x 로 쏜 반직선).
                    // 3차가 없는 글리프(TTF)는 stb 그대로라 지금까지 구운 결과와 같은 바이트.
                    stbtt_vertex* verts = nullptr;
                    const int vertCount = stbtt_GetGlyphShape(&info, g, &verts);
                    bool cubic = false;
                    for(int k = 0; k < vertCount; ++k) {
                        if(verts[k].type == STBTT_vcubic) { cubic = true; break; }
                    }
                    if(cubic) {
                        int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;
                        stbtt_GetGlyphBitmapBoxSubpixel(&info, g, scale, scale, 0.0f, 0.0f, &bx0, &by0, &bx1, &by1);
                        if(bx0 == bx1 || by0 == by1) { stbtt_FreeShape(&info, verts); return; }
                        bx0 -= pad; by0 -= pad; bx1 += pad; by1 += pad;
                        const int w = bx1 - bx0, hh = by1 - by0;
                        // 선분 (x0, y0, x1, y1) — 픽셀 공간, y 아래.
                        yr::Array<float> seg;
                        const float tol = 0.02f;
                        float cx = 0, cy = 0, startX = 0, startY = 0;
                        bool open = false;
                        for(int k = 0; k <= vertCount; ++k) {
                            const bool end = k == vertCount;
                            if(end || verts[k].type == STBTT_vmove) {
                                if(open && (cx != startX || cy != startY)) {
                                    const float s4[4] = { cx, cy, startX, startY };
                                    seg.insert(seg.end(), s4, s4 + 4);
                                }
                                if(end) { break; }
                                cx = startX = float(verts[k].x) * scale;
                                cy = startY = -float(verts[k].y) * scale;
                                open = true;
                                continue;
                            }
                            const stbtt_vertex& v = verts[k];
                            const float px = float(v.x) * scale, py = -float(v.y) * scale;
                            int n = 1;
                            float ax = 0, ay = 0, bx = 0, by = 0;
                            if(v.type == STBTT_vcurve) {
                                ax = float(v.cx) * scale; ay = -float(v.cy) * scale;
                                const float ddx = cx - 2 * ax + px, ddy = cy - 2 * ay + py;
                                n = int(std::ceil(std::sqrt(std::sqrt(ddx * ddx + ddy * ddy) / (4.0f * tol))));
                            }
                            else if(v.type == STBTT_vcubic) {
                                ax = float(v.cx) * scale; ay = -float(v.cy) * scale;
                                bx = float(v.cx1) * scale; by = -float(v.cy1) * scale;
                                const float d1x = cx - 2 * ax + bx, d1y = cy - 2 * ay + by;
                                const float d2x = ax - 2 * bx + px, d2y = ay - 2 * by + py;
                                const float dd = std::sqrt(yr::max(d1x * d1x + d1y * d1y, d2x * d2x + d2y * d2y));
                                n = int(std::ceil(std::sqrt(0.75f * dd / tol)));
                            }
                            n = n < 1 ? 1 : (n > 256 ? 256 : n);
                            float lx = cx, ly = cy;
                            for(int s = 1; s <= n; ++s) {
                                const float tt = float(s) / float(n), it = 1.0f - tt;
                                float qx = px, qy = py;
                                if(s < n && v.type == STBTT_vcurve) {
                                    qx = it * it * cx + 2 * tt * it * ax + tt * tt * px;
                                    qy = it * it * cy + 2 * tt * it * ay + tt * tt * py;
                                }
                                else if(s < n && v.type == STBTT_vcubic) {
                                    qx = it * it * it * cx + 3 * tt * it * it * ax + 3 * tt * tt * it * bx + tt * tt * tt * px;
                                    qy = it * it * it * cy + 3 * tt * it * it * ay + 3 * tt * tt * it * by + tt * tt * tt * py;
                                }
                                const float s4[4] = { lx, ly, qx, qy };
                                seg.insert(seg.end(), s4, s4 + 4);
                                lx = qx; ly = qy;
                            }
                            cx = px; cy = py;
                        }
                        stbtt_FreeShape(&info, verts);
                        im.width = w; im.height = hh; im.offsetX = bx0; im.offsetY = by0;
                        im.pixels.assign(size_t(w) * hh, 0);
                        const size_t segCount = seg.size() / 4;
                        for(int y = 0; y < hh; ++y) {
                            const float sy = float(by0 + y) + 0.5f;
                            for(int x = 0; x < w; ++x) {
                                const float sx = float(bx0 + x) + 0.5f;
                                float best = 1e30f;
                                int winding = 0;
                                for(size_t q = 0; q < segCount; ++q) {
                                    const float x0 = seg[q * 4], y0 = seg[q * 4 + 1], x1 = seg[q * 4 + 2], y1 = seg[q * 4 + 3];
                                    const float dx = x1 - x0, dy = y1 - y0;
                                    const float len2 = dx * dx + dy * dy;
                                    float tt = len2 > 0 ? ((sx - x0) * dx + (sy - y0) * dy) / len2 : 0.0f;
                                    tt = tt < 0 ? 0 : (tt > 1 ? 1 : tt);
                                    const float ex = x0 + tt * dx - sx, ey = y0 + tt * dy - sy;
                                    const float d2 = ex * ex + ey * ey;
                                    if(d2 < best) { best = d2; }
                                    if((y0 <= sy) != (y1 <= sy)) {
                                        const float xc = x0 + (sy - y0) * dx / dy;
                                        if(xc > sx) { winding += y1 > y0 ? 1 : -1; }
                                    }
                                }
                                float dist = std::sqrt(best);
                                if(winding == 0) { dist = -dist; }
                                float val = 128.0f + pixelDistScale * dist;
                                val = val < 0 ? 0 : (val > 255 ? 255 : val);
                                im.pixels[size_t(y) * w + x] = uint8_t(val);
                            }
                        }
                        return;
                    }
                    stbtt_FreeShape(&info, verts);
                    int w = 0, hh = 0, xo = 0, yo = 0;
                    unsigned char* p = stbtt_GetGlyphSDF(&info, scale, g, pad, 128, pixelDistScale, &w, &hh, &xo, &yo);
                    if(!p) { return; }
                    im.width = w; im.height = hh; im.offsetX = xo; im.offsetY = yo;
                    im.pixels.assign(p, size_t(w) * hh);
                    stbtt_FreeSDF(p, nullptr);
                    return;
                }
                int x0, y0, x1, y1;
                stbtt_GetGlyphBitmapBox(&info, g, scale, scale, &x0, &y0, &x1, &y1);
                const int w = x1 - x0, hh = y1 - y0;
                if(w <= 0 || hh <= 0) { return; }
                yr::Array<uint8_t> inner(size_t(w) * hh);
                stbtt_MakeGlyphBitmap(&info, inner.data(), w, hh, w, scale, scale, g);
                im.width = w + 2 * pad; im.height = hh + 2 * pad; im.offsetX = x0 - pad; im.offsetY = y0 - pad;
                im.pixels.assign(size_t(im.width) * im.height, 0);
                for(int y = 0; y < hh; ++y) { std::memcpy(&im.pixels[size_t(y + pad) * im.width + pad], &inner[size_t(y) * w], size_t(w)); }
            });

            yr::FontStrike s{};
            s.mode = spec.mode;
            s.emPixels = float(spec.size);
            s.sdfOnEdge = sdf ? 128.0f / 255.0f : 0.0f;
            s.sdfPixelScale = sdf ? pixelDistScale / 255.0f : 0.0f;
            s.padding = uint32_t(pad);
            s.firstPage = uint32_t(pages.size());
            yr::Array<yr::FontGlyphRect> rects(glyphCount, yr::FontGlyphRect{ yr::FONT_NO_PAGE, 0, 0, 0, 0, 0, 0, 0 });

            yr::Array<stbrp_rect> todo;
            for(uint32_t i = 0; i < glyphCount; ++i) {
                const GlyphImage& im = images[i];
                if(im.pixels.empty()) { continue; }
                if(uint32_t(im.width) > st.pageSize || uint32_t(im.height) > st.pageSize) {
                    std::fprintf(stderr, "%s: 글리프 %u(%dx%d)가 page_size %u 보다 큽니다.\n", args.input.cStr(), glyphs[i], im.width, im.height, st.pageSize);
                    return false;
                }
                if(!fitsI16(im.offsetX) || !fitsI16(im.offsetY)) { return false; }
                stbrp_rect r{};
                r.id = int(i);
                r.w = im.width;
                r.h = im.height;
                todo.pushBack(r);
            }
            yr::Array<stbrp_node> nodes(st.pageSize);
            while(!todo.empty()) {
                stbrp_context ctx;
                stbrp_init_target(&ctx, int(st.pageSize), int(st.pageSize), nodes.data(), int(nodes.size()));
                stbrp_pack_rects(&ctx, todo.data(), int(todo.size()));
                yr::Array<stbrp_rect> rest;
                uint32_t usedW = 0, usedH = 0;
                for(const stbrp_rect& r : todo) {
                    if(!r.was_packed) { rest.pushBack(r); continue; }
                    usedW = yr::max(usedW, uint32_t(r.x + r.w));
                    usedH = yr::max(usedH, uint32_t(r.y + r.h));
                }
                if(rest.size() == todo.size()) { return false; }   // 빈 페이지에 하나도 못 들어감(위에서 막았으므로 없음)
                const uint32_t pw = yr::max(4u, (usedW + 3) / 4 * 4), ph = yr::max(4u, (usedH + 3) / 4 * 4);
                if(pages.size() >= yr::FONT_NO_PAGE) {
                    std::fprintf(stderr, "%s: 페이지가 너무 많습니다.\n", args.input.cStr());
                    return false;
                }
                const uint16_t pageIndex = uint16_t(pages.size());
                yr::Array<uint8_t> r8(size_t(pw) * ph, 0);
                for(const stbrp_rect& r : todo) {
                    if(!r.was_packed) { continue; }
                    const GlyphImage& im = images[size_t(r.id)];
                    for(int y = 0; y < im.height; ++y) { std::memcpy(&r8[size_t(r.y + y) * pw + size_t(r.x)], &im.pixels[size_t(y) * im.width], size_t(im.width)); }
                    rects[size_t(r.id)] = { pageIndex, uint16_t(r.x), uint16_t(r.y), uint16_t(r.w), uint16_t(r.h), int16_t(im.offsetX), int16_t(im.offsetY), 0 };
                }
                BakedPage bp;
                if(!encodePage(st, r8, pw, ph, &bp)) { return false; }
                pages.pushBack(std::move(bp));
                todo.swap(rest);
                // stbrp 는 입력 순서를 섞어 돌려주므로, 다음 페이지의 입력 순서가 굽기마다 같도록 번호로 다시 줄 세웁니다.
                yr::sort(todo.begin(), todo.end(), [](const stbrp_rect& a, const stbrp_rect& b) { return a.id < b.id; });
            }
            s.pageCount = uint32_t(pages.size()) - s.firstPage;
            if(s.pageCount == 0) {
                std::fprintf(stderr, "%s: %s %u 굽기에 그릴 글리프가 없습니다.\n", args.input.cStr(), sdf ? "sdf" : "bitmap", spec.size);
                return false;
            }
            strikeTable.pushBack(s);
            rectTable.insert(rectTable.end(), rects.begin(), rects.end());
        }

        // 쓰기(표 순서는 yr_font_format.h)
        h.glyphCount = glyphCount;
        h.strikeCount = uint32_t(strikeTable.size());
        h.codepointCount = uint32_t(cpTable.size());
        h.kerningCount = uint32_t(kernTable.size());
        h.verticalSubstitutionCount = uint32_t(subTable.size());
        h.pageCount = uint32_t(pages.size());
        yr::Array<uint8_t>& o = *fileOut;
        o.assign(sizeof(h), 0);
        put(o, strikeTable); put(o, glyphTable); put(o, rectTable); put(o, cpTable); put(o, kernTable); put(o, subTable);
        const size_t pageTable = o.size();
        o.resize(o.size() + pages.size() * sizeof(yr::FontPage));
        for(BakedPage& p : pages) {
            while(o.size() % 4) { o.pushBack(0); }
            if(o.size() + p.data.size() > 0xFFFFFFFFull) { return false; }
            p.page.offset = uint32_t(o.size());
            p.page.size = uint32_t(p.data.size());
            o.insert(o.end(), p.data.begin(), p.data.end());
        }
        for(size_t i = 0; i < pages.size(); ++i) { std::memcpy(o.data() + pageTable + i * sizeof(yr::FontPage), &pages[i].page, sizeof(yr::FontPage)); }
        h.fileSize = uint32_t(o.size());
        std::memcpy(o.data(), &h, sizeof(h));

        const double sec = (yr::TimePoint::now() - t0).seconds();
        std::printf("%s: 글리프 %u(코드 포인트 %zu, 없음 %zu), 커닝 %zu, 세로 대체 %zu, 굽기 %zu, 페이지 %zu, %zu 바이트, %.2f 초\n",
                    args.output.cStr(), glyphCount, cpTable.size(), missing.size(), kernTable.size(), subTable.size(),
                    strikeTable.size(), pages.size(), o.size(), sec);
        if(!missing.empty()) {
            std::printf("  글꼴에 없는 코드 포인트:");
            for(size_t i = 0; i < missing.size() && i < 16; ++i) { std::printf(" U+%04X", missing[i]); }
            std::printf(missing.size() > 16 ? " ...\n" : "\n");
        }
        return true;
    }

    // ---------------------------------------------------------------- 산출물

    yr::String makeEmbedHeader(const yr::Array<uint8_t>& bytes, const yr::String& symbol, const yr::String& sourceName) {
        std::ostringstream os;
        os << "// yr_fontbake 가 만든 파일입니다. 고치지 마십시오. 원본: " << sourceName.cStr() << "\n";
        os << "#pragma once\n#include <cstddef>\n\n";
        os << "alignas(8) inline constexpr unsigned char " << symbol.cStr() << "[] = {";
        static const char HEX[] = "0123456789abcdef";
        for(size_t i = 0; i < bytes.size(); ++i) {
            if(i % 16 == 0) { os << "\n    "; }
            os << "0x" << HEX[bytes[i] >> 4] << HEX[bytes[i] & 15] << ',';
        }
        os << "\n};\n";
        os << "inline constexpr std::size_t " << symbol.cStr() << "_size = sizeof(" << symbol.cStr() << ");\n";
        const std::string s = os.str();
        return yr::String(s.data(), s.size());
    }

    yr::String makeDepfile(const yr::String& output, const yr::Array<yr::String>& dependencies) {
        auto escape = [](yr::StringView s) {
            yr::String r;
            for(char c : s) {
                if(c == ' ' || c == '#') { r += '\\'; }
                if(c == '$') { r += '$'; }
                r += c;
            }
            return r;
        };
        yr::String text = escape(fs::path(output.cStr()).generic_string().c_str()) + ":";
        for(const yr::String& d : dependencies) { text += " \\\n  " + escape(d); }
        text += "\n";
        return text;
    }

    bool writeFileAtomic(const yr::String& path, const void* data, size_t size) {
        std::error_code ec;
        fs::path p(path.cStr());
        if(p.has_parent_path()) { fs::create_directories(p.parent_path(), ec); }
        yr::String tmp = path + ".tmp";
        {
            std::ofstream f(tmp.cStr(), std::ios::binary | std::ios::trunc);
            if(!f) {
                std::fprintf(stderr, "%s: 쓸 수 없습니다.\n", tmp.cStr());
                return false;
            }
            f.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
            if(!f) {
                std::fprintf(stderr, "%s: 쓰다가 실패했습니다.\n", tmp.cStr());
                f.close();
                fs::remove(tmp.cStr(), ec);
                return false;
            }
        }
        fs::rename(tmp.cStr(), p, ec);
        if(ec) {
            std::fprintf(stderr, "%s: 이름을 바꾸지 못했습니다(%s).\n", path.cStr(), ec.message().c_str());
            fs::remove(tmp.cStr(), ec);
            return false;
        }
        return true;
    }

    void removeFile(const yr::String& path) {
        if(path.empty()) { return; }
        std::error_code ec;
        fs::remove(path.cStr(), ec);
        fs::remove((path + ".tmp").cStr(), ec);
    }

    bool printInfo(const yr::String& path) {
        yr::Array<uint8_t> b;
        if(!readFile(path.cStr(), &b) || b.size() < sizeof(yr::FontFileHeader)) {
            std::fprintf(stderr, "%s: 읽을 수 없습니다.\n", path.cStr());
            return false;
        }
        yr::FontFileHeader h;
        std::memcpy(&h, b.data(), sizeof(h));
        if(h.magic != yr::FONT_FILE_MAGIC || h.version != yr::FONT_FILE_VERSION || h.fileSize != b.size()) {
            std::fprintf(stderr, "%s: .yrfont 가 아니거나 판이 다릅니다.\n", path.cStr());
            return false;
        }
        std::printf("%s: %u 바이트\n", path.cStr(), h.fileSize);
        std::printf("  unitsPerEm %d, ascent %d, descent %d, lineGap %d%s\n", h.unitsPerEm, h.ascent, h.descent, h.lineGap,
                    (h.flags & yr::FONT_FLAG_VERTICAL) ? "" : ", 세로 없음");
        if(h.flags & yr::FONT_FLAG_VERTICAL) { std::printf("  세로 ascent %d, descent %d, lineGap %d\n", h.verticalAscent, h.verticalDescent, h.verticalLineGap); }
        std::printf("  글리프 %u, 코드 포인트 %u, 커닝 %u, 세로 대체 %u, 굽기 %u, 페이지 %u\n", h.glyphCount, h.codepointCount, h.kerningCount,
                    h.verticalSubstitutionCount, h.strikeCount, h.pageCount);
        const size_t strikeOff = sizeof(h);
        const size_t pageOff = strikeOff + size_t(h.strikeCount) * sizeof(yr::FontStrike) + size_t(h.glyphCount) * sizeof(yr::FontGlyph)
            + size_t(h.strikeCount) * h.glyphCount * sizeof(yr::FontGlyphRect) + size_t(h.codepointCount) * sizeof(yr::FontCodepoint)
            + size_t(h.kerningCount) * sizeof(yr::FontKerning) + size_t(h.verticalSubstitutionCount) * sizeof(yr::FontSubstitution);
        if(pageOff + size_t(h.pageCount) * sizeof(yr::FontPage) > b.size()) { return false; }
        for(uint32_t s = 0; s < h.strikeCount; ++s) {
            yr::FontStrike k;
            std::memcpy(&k, b.data() + strikeOff + s * sizeof(k), sizeof(k));
            std::printf("  굽기 %u: %s %g px, 여백 %u, 페이지 %u~%u", s, k.mode == yr::FontStrikeMode::SDF ? "sdf" : "bitmap", k.emPixels, k.padding,
                        k.firstPage, k.firstPage + k.pageCount - 1);
            if(k.mode == yr::FontStrikeMode::SDF) { std::printf(", 경계 %.4f, 픽셀당 %.5f", k.sdfOnEdge, k.sdfPixelScale); }
            std::printf("\n");
            for(uint32_t p = k.firstPage; p < k.firstPage + k.pageCount && p < h.pageCount; ++p) {
                yr::FontPage pg;
                std::memcpy(&pg, b.data() + pageOff + p * sizeof(pg), sizeof(pg));
                std::printf("    페이지 %u: %s %ux%u 밉 %u, %u 바이트\n", p, pg.encoding == yr::FontPageEncoding::BASIS ? "basis" : "raw",
                            pg.width, pg.height, pg.mipLevels, pg.size);
            }
        }
        return true;
    }
}

int main(int argc, char** argv) {
    if(argc == 3 && std::strcmp(argv[1], "--info") == 0) { return yrfb::printInfo(argv[2]) ? 0 : 1; }
    yrfb::Args a;
    if(!yrfb::parseArgs(argc, argv, &a)) { return yrfb::usage(); }
    basisu::basisu_encoder_init();
    yr::Array<uint8_t> bytes;
    yr::Array<yr::String> deps;
    bool ok = yrfb::bake(a, &bytes, &deps);
    ok = ok && yrfb::writeFileAtomic(a.output, bytes.data(), bytes.size());
    if(ok && !a.header.empty()) {
        const yr::String text = yrfb::makeEmbedHeader(bytes, a.symbol, a.input);
        ok = yrfb::writeFileAtomic(a.header, text.data(), text.size());
    }
    if(ok && !a.depfile.empty()) {
        const yr::String text = yrfb::makeDepfile(a.output, deps);
        ok = yrfb::writeFileAtomic(a.depfile, text.data(), text.size());
    }
    if(!ok) {
        yrfb::removeFile(a.output);
        yrfb::removeFile(a.header);
        yrfb::removeFile(a.depfile);
        return 1;
    }
    return 0;
}
