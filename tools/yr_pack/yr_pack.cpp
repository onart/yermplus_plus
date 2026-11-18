// yr_pack: 애셋 팩 굽는 도구(구운 파일들 → .yrpack). 형식은 src/core/yr_pack_format.h, 읽기는 src/platform/yr_file.h.
//
//   yr_pack <목록> -o <out.yrpack> [--root <폴더>] [--header <out.h> --source <out.cpp> --symbol <이름>] [--depfile <out.d>]
//   yr_pack --info <file.yrpack>
//
// 목록 파일은 줄마다 애셋 하나입니다(UTF-8, 첫 글자가 # 인 줄과 빈 줄은 건너뜀). 칸은 공백·탭으로 나눕니다(칸 안에 공백 없음).
//   <묶음> <코덱> <타입> <가상 경로> <파일> [stream]
//     묶음      함께 읽히는 단위의 이름. 처음 나온 순서대로 묶음 번호가 붙습니다.
//     코덱      none | lz4 | zstd, 뒤에 :<수준> 을 붙일 수 있음(lz4 는 LZ4HC 수준 1~12, 기본 9 / zstd 는 1~22, 기본 19).
//               한 묶음 안에서 같은 코덱(수준까지)의 애셋은 한 영역으로 붙여 통째로 압축합니다. 영역은 묶음 안에서 처음 나온 순서입니다.
//     타입      AssetType 열거자 이름(SHADER FONT STRING_TABLE AUDIO TEXTURE BLOB UI_DOCUMENT UI_STYLE UI_ATLAS MESH MATERIAL MODEL PIPELINE_DESC STAGE).
//     가상 경로 런타임이 찾는 이름. '/' 로 나누고, 빈 칸·'\'·앞뒤 '/' 는 안 됩니다. ASCII 대문자는 소문자로 접고(ASCII 밖은 접지 않으므로
//               경고), 접은 뒤 같은 (타입, 경로)가 둘이면 실패입니다.
//     파일      구운 파일. --root(없으면 목록 파일의 폴더) 기준 상대 경로 가능.
//     stream    조금씩 읽을 애셋(AssetStream::open(타입, 경로), STREAM 소리 등). 압축 영역은 조금씩 읽을 수 없으므로 코덱이 none 이 아니면 실패입니다.
//   include <목록>
//     다른 목록 파일을 그 자리에 끼웁니다(빌드 때 생기는 목록 — yr_gltf 의 <이름>.yrpack.lst 등). 상대 경로는 이 줄이 든 목록의 파일 기준
//     폴더(맨 위 목록은 --root) 기준이고, 끼운 목록 안의 파일·include 는 끼운 목록의 폴더 기준입니다. 8 단까지(돌고 돌면 거기서 실패).
//     끼운 목록도 depfile 에 들어갑니다.
//
// 같은 입력이면 같은 출력입니다(시각·경로가 결과에 들어가지 않음). 압축한 영역은 바로 풀어 원본과 대조합니다.
// 실패하면 산출물(.yrpack·헤더·depfile)을 지우고 1 로 끝납니다. 다시 굽는 판단은 빌드 시스템(CMake DEPFILE)만 합니다.
// 순환 의존 검사는 아직 없습니다(지금 형식들은 의존 목록이 없음). 로더 계약(K3)이 의존 목록을 정할 때 여기에 붙입니다.

#include "yr_array.h"
#include "yr_map.h"
#include "yr_pack_format.h"
#include "yr_string.h"

#include <zstd/zstd.h>
#include <lz4/lz4.h>
#include <lz4/lz4hc.h>

#include "yr_algorithm.h"
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include "yr_unique_ptr.h"
#include <sstream>
#include <string>

namespace fs = std::filesystem;

namespace yrpk {

    struct Args {
        yr::String input;
        yr::String output;
        yr::String root;
        yr::String header;
        yr::String source;
        yr::String symbol;
        yr::String depfile;
    };

    struct Item {
        size_t line = 0;
        yr::AssetType type{};
        yr::String path;   // 접은 것
        yr::String file;   // 찾은 실제 경로
        yr::Array<uint8_t> data;
        uint32_t region = 0;
        uint64_t offset = 0;
    };

    struct Region {
        uint32_t bundle = 0;
        yr::PackCodec codec{};
        int level = 0;
        yr::Array<size_t> items;
        yr::Array<uint8_t> raw;
        yr::Array<uint8_t> stored;
    };

    struct Bundle {
        yr::String name;
        yr::Array<uint32_t> regions;
    };

    const char* const TYPE_NAMES[yr::ASSET_TYPE_COUNT] = { "SHADER", "FONT", "STRING_TABLE", "AUDIO", "TEXTURE", "BLOB", "UI_DOCUMENT", "UI_STYLE", "UI_ATLAS", "MESH", "MATERIAL", "MODEL", "PIPELINE_DESC", "STAGE" };
    const char* const CODEC_NAMES[yr::PACK_CODEC_COUNT] = { "none", "lz4", "zstd" };

    int usage() {
        std::fprintf(stderr,
                     "yr_pack <목록> -o <out.yrpack> [--root <폴더>] [--header <h> --source <cpp> --symbol <이름>] [--depfile <d>]\n"
                     "yr_pack --info <file.yrpack>\n");
        return 1;
    }

    bool parseArgs(int argc, char** argv, Args* a) {
        for(int i = 1; i < argc; ++i) {
            yr::String s = argv[i];
            auto next = [&](yr::String* v) {
                if(i + 1 >= argc) {
                    std::fprintf(stderr, "yr_pack: %s 뒤에 값이 없습니다.\n", s.cStr());
                    return false;
                }
                *v = argv[++i];
                return true;
            };
            if(s == "-o") { if(!next(&a->output)) { return false; } }
            else if(s == "--root") { if(!next(&a->root)) { return false; } }
            else if(s == "--header") { if(!next(&a->header)) { return false; } }
            else if(s == "--source") { if(!next(&a->source)) { return false; } }
            else if(s == "--symbol") { if(!next(&a->symbol)) { return false; } }
            else if(s == "--depfile") { if(!next(&a->depfile)) { return false; } }
            else if(!s.empty() && s[0] == '-') {
                std::fprintf(stderr, "yr_pack: 모르는 옵션 %s\n", s.cStr());
                return false;
            }
            else if(!a->input.empty()) {
                std::fprintf(stderr, "yr_pack: 목록은 하나만 받습니다(%s).\n", s.cStr());
                return false;
            }
            else { a->input = std::move(s); }
        }
        if(a->input.empty() || a->output.empty()) { return false; }
        if(a->header.empty() != a->symbol.empty() || a->header.empty() != a->source.empty()) {
            std::fprintf(stderr, "yr_pack: --header·--source·--symbol 은 함께 줍니다.\n");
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

    // ---------------------------------------------------------------- 굽기

    bool bake(const Args& args, yr::Array<uint8_t>* fileOut, yr::Array<yr::String>* deps) {
        const fs::path listPath = fs::u8path(args.input.cStr());
        std::ifstream lf(listPath, std::ios::binary);
        if(!lf) {
            std::fprintf(stderr, "%s: 목록을 열 수 없습니다.\n", args.input.cStr());
            return false;
        }
        deps->pushBack(fs::absolute(listPath).generic_u8string().c_str());
        const fs::path root = args.root.empty() ? fs::absolute(listPath).parent_path() : fs::u8path(args.root.cStr());

        // 읽는 목록들(include 로 들어간 것이 위). 끼운 목록의 파일은 그 목록의 폴더 기준입니다.
        struct ListFile {
            yr::UniquePtr<std::ifstream> in;
            yr::String name;
            fs::path root;
            size_t lineNo = 0;
        };
        yr::Array<ListFile> lists;
        lists.pushBack(ListFile{ yr::makeUnique<std::ifstream>(std::move(lf)), args.input.clone(), root, 0 });

        yr::Array<Item> items;
        yr::Array<Bundle> bundles;
        yr::Array<Region> regions;
        yr::Map<yr::String, uint32_t> bundleIndex;
        yr::Map<yr::Pair<uint32_t, yr::String>, yr::String> seen;   // (타입, 경로) → 목록:줄
        std::string line;
        bool ok = true;
        auto fail = [&](const char* what, yr::StringView detail) {
            std::fprintf(stderr, "%s:%zu: %s%s%.*s\n", lists.back().name.cStr(), lists.back().lineNo, what, detail.empty() ? "" : ": ", int(detail.size()), detail.data());
            ok = false;
        };
        while(!lists.empty()) {
            if(!std::getline(*lists.back().in, line)) { lists.popBack(); continue; }
            const size_t lineNo = ++lists.back().lineNo;
            const fs::path listRoot = lists.back().root;
            if(!line.empty() && line.back() == '\r') { line.pop_back(); }
            if(lineNo == 1 && line.size() >= 3 && line.compare(0, 3, "\xEF\xBB\xBF") == 0) { line.erase(0, 3); }
            std::istringstream ls(line);
            yr::Array<yr::String> f;
            for(std::string t; ls >> t;) { f.pushBack(yr::String(t.data(), t.size())); }
            if(f.empty() || f[0][0] == '#') { continue; }
            if(f[0] == "include") {
                if(f.size() != 2) { fail("include 는 칸이 2 개(include <목록>)여야 합니다", yr::StringView(line.data(), line.size())); continue; }
                if(lists.size() >= 8) { fail("include 가 너무 깊습니다(8 단 상한, 돌고 도는지 보십시오)", f[1]); continue; }
                fs::path inc = fs::u8path(f[1].cStr());
                if(inc.is_relative()) { inc = listRoot / inc; }
                auto in = yr::makeUnique<std::ifstream>(inc, std::ios::binary);
                deps->pushBack(fs::absolute(inc).generic_u8string().c_str());
                if(!*in) { fail("끼울 목록을 열 수 없습니다", inc.generic_u8string().c_str()); continue; }
                lists.pushBack(ListFile{ std::move(in), inc.generic_u8string().c_str(), fs::absolute(inc).parent_path(), 0 });
                continue;
            }
            if(f.size() != 5 && f.size() != 6) { fail("칸이 5 개(또는 끝에 stream)여야 합니다", yr::StringView(line.data(), line.size())); continue; }
            const bool stream = f.size() == 6;
            if(stream && f[5] != "stream") { fail("여섯째 칸은 stream 만 됩니다", f[5]); continue; }

            // 코덱
            yr::String codecName = f[1].clone();
            int level = 0;
            const size_t colon = codecName.find(':');
            if(colon != yr::String::NPOS) {
                const yr::String lv = codecName.substr(colon + 1);
                codecName.resize(colon);
                char* end = nullptr;
                const long v = std::strtol(lv.cStr(), &end, 10);
                if(lv.empty() || *end != '\0') { fail("코덱 수준이 정수가 아닙니다", lv); continue; }
                level = int(v);
            }
            uint32_t codec = yr::PACK_CODEC_COUNT;
            for(uint32_t c = 0; c < yr::PACK_CODEC_COUNT; ++c) { if(codecName == CODEC_NAMES[c]) { codec = c; } }
            if(codec == yr::PACK_CODEC_COUNT) { fail("모르는 코덱", codecName); continue; }
            if(codec == uint32_t(yr::PackCodec::NONE)) {
                if(colon != yr::String::NPOS) { fail("none 에는 수준이 없습니다", f[1]); continue; }
            }
            else if(codec == uint32_t(yr::PackCodec::LZ4)) {
                if(colon == yr::String::NPOS) { level = 9; }
                if(level < 1 || level > LZ4HC_CLEVEL_MAX) { fail("lz4 수준은 1~12 입니다", f[1]); continue; }
            }
            else if(codec == uint32_t(yr::PackCodec::ZSTD)) {
                if(colon == yr::String::NPOS) { level = 19; }
                if(level < 1 || level > ZSTD_maxCLevel()) { fail("zstd 수준은 1~22 입니다", f[1]); continue; }
            }
            if(stream && codec != uint32_t(yr::PackCodec::NONE)) {
                fail("stream 애셋은 압축 영역에 넣을 수 없습니다(코덱 none 으로)", f[1]);
                continue;
            }

            // 타입
            uint32_t type = yr::ASSET_TYPE_COUNT;
            for(uint32_t t = 0; t < yr::ASSET_TYPE_COUNT; ++t) { if(f[2] == TYPE_NAMES[t]) { type = t; } }
            if(type == yr::ASSET_TYPE_COUNT) { fail("모르는 타입", f[2]); continue; }

            // 가상 경로
            yr::String vp = f[3].clone();
            if(vp.front() == '/' || vp.back() == '/' || vp.find("//") != yr::String::NPOS || vp.find('\\') != yr::String::NPOS) {
                fail("가상 경로가 맞지 않습니다('/' 로 나누고 빈 칸·'\\'·앞뒤 '/' 없이)", vp);
                continue;
            }
            bool nonAscii = false;
            for(char& c : vp) {
                if(c >= 'A' && c <= 'Z') { c = char(c - 'A' + 'a'); }
                if(static_cast<unsigned char>(c) >= 0x80) { nonAscii = true; }
            }
            if(nonAscii) {
                std::fprintf(stderr, "%s:%zu: 경고: 가상 경로에 ASCII 밖 글자가 있습니다. 대소문자는 ASCII 만 접습니다: %s\n",
                             lists.back().name.cStr(), lineNo, vp.cStr());
            }
            yr::Pair<uint32_t, yr::String> key{ type, vp.clone() };
            if(const yr::String* dup = seen.find(key)) {
                fail("같은 (타입, 가상 경로)가 이미 있습니다", vp + " (" + *dup + ")");
                continue;
            }
            seen.tryEmplace(std::move(key), lists.back().name + ":" + yr::String::number(lineNo));

            // 파일
            fs::path file = fs::u8path(f[4].cStr());
            if(file.is_relative()) { file = listRoot / file; }
            Item it;
            it.line = lineNo;
            it.type = yr::AssetType(type);
            it.path = std::move(vp);
            it.file = file.generic_u8string().c_str();
            deps->pushBack(fs::absolute(file).generic_u8string().c_str());
            if(!readFile(file, &it.data)) { fail("파일을 읽을 수 없습니다", it.file); continue; }
            // 장 저널(spec-17 T6 P6): 정리 안 된 장 — 굽기는 바탕으로(경고만)
            if(it.type == yr::AssetType::STAGE) {
                fs::path journal = file;
                journal += ".journal";
                std::error_code jec;
                if(fs::exists(journal, jec)) {
                    std::fprintf(stderr, "%s:%zu: 경고: 정리 안 된 저널이 있습니다(바탕으로 굽습니다 — 툴에서 Consolidate): %s\n",
                                 lists.back().name.cStr(), lineNo, journal.generic_u8string().c_str());
                }
            }

            // 묶음·영역
            uint32_t* bi = bundleIndex.find(f[0]);
            if(!bi) {
                bi = bundleIndex.tryEmplace(f[0].clone(), uint32_t(bundles.size())).first;
                bundles.pushBack({ f[0].clone(), {} });
            }
            Bundle& b = bundles[*bi];
            uint32_t ri = ~0u;
            for(uint32_t r : b.regions) {
                if(uint32_t(regions[r].codec) == codec && regions[r].level == level) { ri = r; }
            }
            if(ri == ~0u) {
                ri = uint32_t(regions.size());
                Region g;
                g.bundle = *bi;
                g.codec = yr::PackCodec(codec);
                g.level = level;
                regions.pushBack(std::move(g));
                b.regions.pushBack(ri);
            }
            it.region = ri;
            regions[ri].items.pushBack(items.size());
            items.pushBack(std::move(it));
        }
        if(!ok) { return false; }
        if(items.empty()) {
            std::fprintf(stderr, "%s: 애셋이 하나도 없습니다.\n", args.input.cStr());
            return false;
        }

        // 영역 번호를 묶음 순서로 다시 매깁니다(묶음 b 의 영역이 이어지게).
        yr::Array<uint32_t> remap(regions.size());
        yr::Array<Region> ordered;
        for(uint32_t b = 0; b < bundles.size(); ++b) {
            for(uint32_t& r : bundles[b].regions) {
                remap[r] = uint32_t(ordered.size());
                ordered.pushBack(std::move(regions[r]));
                r = remap[r];
            }
        }
        regions = std::move(ordered);
        for(Item& it : items) { it.region = remap[it.region]; }

        // 영역 안을 늘어놓고(8 바이트 정렬) 압축합니다.
        for(uint32_t r = 0; r < regions.size(); ++r) {
            Region& g = regions[r];
            for(size_t i : g.items) {
                while(g.raw.size() % 8) { g.raw.pushBack(0); }
                items[i].offset = g.raw.size();
                g.raw.insert(g.raw.end(), items[i].data.begin(), items[i].data.end());
            }
            if(g.codec == yr::PackCodec::NONE) {
                g.stored = g.raw.clone();
            }
            else if(g.codec == yr::PackCodec::LZ4) {
                if(g.raw.size() > size_t(LZ4_MAX_INPUT_SIZE)) {
                    std::fprintf(stderr, "묶음 %s 의 lz4 영역이 LZ4 한계(%d 바이트)를 넘습니다. 묶음을 나누십시오.\n",
                                 bundles[g.bundle].name.cStr(), LZ4_MAX_INPUT_SIZE);
                    return false;
                }
                g.stored.resize(size_t(LZ4_compressBound(int(g.raw.size()))));
                const int n = LZ4_compress_HC(reinterpret_cast<const char*>(g.raw.data()), reinterpret_cast<char*>(g.stored.data()),
                                              int(g.raw.size()), int(g.stored.size()), g.level);
                if(n <= 0 && !g.raw.empty()) {
                    std::fprintf(stderr, "lz4 압축 실패(묶음 %s)\n", bundles[g.bundle].name.cStr());
                    return false;
                }
                g.stored.resize(size_t(n));
                yr::Array<uint8_t> check(g.raw.size());
                const int back = LZ4_decompress_safe(reinterpret_cast<const char*>(g.stored.data()), reinterpret_cast<char*>(check.data()),
                                                     int(g.stored.size()), int(check.size()));
                if(back != int(g.raw.size()) || check != g.raw) {
                    std::fprintf(stderr, "lz4 대조 실패(묶음 %s)\n", bundles[g.bundle].name.cStr());
                    return false;
                }
            }
            else if(g.codec == yr::PackCodec::ZSTD) {
                g.stored.resize(ZSTD_compressBound(g.raw.size()));
                const size_t n = ZSTD_compress(g.stored.data(), g.stored.size(), g.raw.data(), g.raw.size(), g.level);
                if(ZSTD_isError(n)) {
                    std::fprintf(stderr, "zstd 압축 실패(묶음 %s): %s\n", bundles[g.bundle].name.cStr(), ZSTD_getErrorName(n));
                    return false;
                }
                g.stored.resize(n);
                yr::Array<uint8_t> check(g.raw.size());
                const size_t back = ZSTD_decompress(check.data(), check.size(), g.stored.data(), g.stored.size());
                if(ZSTD_isError(back) || back != g.raw.size() || check != g.raw) {
                    std::fprintf(stderr, "zstd 대조 실패(묶음 %s)\n", bundles[g.bundle].name.cStr());
                    return false;
                }
            }
        }

        // 경로 글자 표: 묶음 이름, 그다음 항목 경로(정렬 순).
        yr::Array<size_t> order(items.size());
        for(size_t i = 0; i < order.size(); ++i) { order[i] = i; }
        yr::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
            if(items[a].type != items[b].type) { return items[a].type < items[b].type; }
            const yr::String& x = items[a].path;
            const yr::String& y = items[b].path;
            const int c = std::memcmp(x.data(), y.data(), yr::min(x.size(), y.size()));
            if(c != 0) { return c < 0; }
            return x.size() < y.size();
        });
        yr::Array<char> chars;
        yr::Array<yr::PackBundle> bundleTable;
        for(uint32_t b = 0; b < bundles.size(); ++b) {
            yr::PackBundle d{};
            d.nameOffset = uint32_t(chars.size());
            d.nameLength = uint32_t(bundles[b].name.size());
            d.firstRegion = bundles[b].regions.front();
            d.regionCount = uint32_t(bundles[b].regions.size());
            chars.insert(chars.end(), bundles[b].name.data(), bundles[b].name.data() + bundles[b].name.size());
            chars.pushBack('\0');
            bundleTable.pushBack(d);
        }
        yr::Array<yr::PackEntry> entryTable;
        for(size_t i : order) {
            const Item& it = items[i];
            yr::PackEntry e{};
            e.type = it.type;
            e.pathOffset = uint32_t(chars.size());
            e.pathLength = uint32_t(it.path.size());
            e.region = it.region;
            e.offset = it.offset;
            e.size = it.data.size();
            // 내용 해시(FNV-1a 64, 툴의 다시 붙이기가 바뀐 애셋을 고름 — spec-17 T4)
            e.contentHash = 14695981039346656037ull;
            for(uint8_t c : it.data) {
                e.contentHash ^= c;
                e.contentHash *= 1099511628211ull;
            }
            chars.insert(chars.end(), it.path.data(), it.path.data() + it.path.size());
            chars.pushBack('\0');
            entryTable.pushBack(e);
        }
        if(chars.size() > 0xFFFFFFFFull) {
            std::fprintf(stderr, "경로 글자 표가 너무 큽니다.\n");
            return false;
        }

        // 쓰기(표 순서는 yr_pack_format.h)
        yr::PackFileHeader h{};
        h.magic = yr::PACK_FILE_MAGIC;
        h.version = yr::PACK_FILE_VERSION;
        h.bundleCount = uint32_t(bundleTable.size());
        h.regionCount = uint32_t(regions.size());
        h.entryCount = uint32_t(entryTable.size());
        h.pathBytes = uint32_t(chars.size());
        yr::Array<uint8_t>& o = *fileOut;
        o.assign(sizeof(h), 0);
        auto put = [&](const void* p, size_t n) {
            const uint8_t* b = static_cast<const uint8_t*>(p);
            o.insert(o.end(), b, b + n);
        };
        put(bundleTable.data(), bundleTable.size() * sizeof(yr::PackBundle));
        const size_t regionTable = o.size();
        o.resize(o.size() + regions.size() * sizeof(yr::PackRegion));
        put(entryTable.data(), entryTable.size() * sizeof(yr::PackEntry));
        put(chars.data(), chars.size());
        uint64_t rawTotal = 0;
        for(uint32_t r = 0; r < regions.size(); ++r) {
            while(o.size() % 8) { o.pushBack(0); }
            yr::PackRegion g{};
            g.codec = regions[r].codec;
            g.bundle = regions[r].bundle;
            g.offset = o.size();
            g.storedSize = regions[r].stored.size();
            g.rawSize = regions[r].raw.size();
            rawTotal += g.rawSize;
            put(regions[r].stored.data(), regions[r].stored.size());
            std::memcpy(o.data() + regionTable + r * sizeof(g), &g, sizeof(g));
        }
        h.fileSize = o.size();
        std::memcpy(o.data(), &h, sizeof(h));

        std::printf("%s: 애셋 %zu, 묶음 %zu, 영역 %zu, %zu 바이트(영역 원본 %llu 바이트)\n", args.output.cStr(), items.size(), bundles.size(),
                    regions.size(), o.size(), static_cast<unsigned long long>(rawTotal));
        return true;
    }

    // ---------------------------------------------------------------- 산출물

    yr::String makeEmbedHeader(const yr::Array<uint8_t>& bytes, const yr::String& symbol, const yr::String& sourceName) {
        std::ostringstream os;
        os << "// yr_pack 이 만든 파일입니다. 고치지 마십시오. 원본: " << sourceName.cStr() << "\n";
        os << "// yr::attachAssetPack(" << symbol.cStr() << ", " << symbol.cStr() << "_size) 로 붙입니다(platform/yr_file.h).\n";
        os << "// 바이트는 짝인 .cpp(--source)에 있습니다(팩의 _embed 정적 라이브러리로 한 번만 컴파일).\n";
        os << "#pragma once\n#include <cstddef>\n\n";
        os << "alignas(8) extern const unsigned char " << symbol.cStr() << "[];\n";
        os << "inline constexpr std::size_t " << symbol.cStr() << "_size = " << bytes.size() << ";\n";
        const std::string s = os.str();
        return yr::String(s.data(), s.size());
    }

    yr::String makeEmbedSource(const yr::Array<uint8_t>& bytes, const yr::String& symbol, const yr::String& sourceName) {
        std::ostringstream os;
        os << "// yr_pack 이 만든 파일입니다. 고치지 마십시오. 원본: " << sourceName.cStr() << "\n";
        os << "\nalignas(8) extern const unsigned char " << symbol.cStr() << "[] = {";
        static const char HEX[] = "0123456789abcdef";
        for(size_t i = 0; i < bytes.size(); ++i) {
            if(i % 16 == 0) { os << "\n    "; }
            os << "0x" << HEX[bytes[i] >> 4] << HEX[bytes[i] & 15] << ',';
        }
        os << "\n};\n";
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
        if(!readFile(fs::u8path(path.cStr()), &b) || b.size() < sizeof(yr::PackFileHeader)) {
            std::fprintf(stderr, "%s: 읽을 수 없습니다.\n", path.cStr());
            return false;
        }
        yr::PackFileHeader h;
        std::memcpy(&h, b.data(), sizeof(h));
        if(h.magic != yr::PACK_FILE_MAGIC || h.version != yr::PACK_FILE_VERSION || h.fileSize != b.size()) {
            std::fprintf(stderr, "%s: .yrpack 이 아니거나 판이 다릅니다.\n", path.cStr());
            return false;
        }
        const size_t bundleOff = sizeof(h);
        const size_t regionOff = bundleOff + size_t(h.bundleCount) * sizeof(yr::PackBundle);
        const size_t entryOff = regionOff + size_t(h.regionCount) * sizeof(yr::PackRegion);
        const size_t charOff = entryOff + size_t(h.entryCount) * sizeof(yr::PackEntry);
        if(charOff + h.pathBytes > b.size()) { return false; }
        const char* chars = reinterpret_cast<const char*>(b.data() + charOff);
        auto inChars = [&](uint32_t o, uint32_t n) { return uint64_t(o) + n < h.pathBytes; };
        std::printf("%s: %llu 바이트, 묶음 %u, 영역 %u, 애셋 %u\n", path.cStr(), static_cast<unsigned long long>(h.fileSize),
                    h.bundleCount, h.regionCount, h.entryCount);
        for(uint32_t i = 0; i < h.bundleCount; ++i) {
            yr::PackBundle d;
            std::memcpy(&d, b.data() + bundleOff + i * sizeof(d), sizeof(d));
            std::printf("  묶음 %u %s: 영역 %u~%u\n", i, inChars(d.nameOffset, d.nameLength) ? chars + d.nameOffset : "?", d.firstRegion,
                        d.firstRegion + d.regionCount - 1);
        }
        for(uint32_t i = 0; i < h.regionCount; ++i) {
            yr::PackRegion g;
            std::memcpy(&g, b.data() + regionOff + i * sizeof(g), sizeof(g));
            std::printf("  영역 %u: %s, 묶음 %u, 자리 %llu, %llu → %llu 바이트\n", i,
                        uint32_t(g.codec) < yr::PACK_CODEC_COUNT ? CODEC_NAMES[uint32_t(g.codec)] : "?", g.bundle,
                        static_cast<unsigned long long>(g.offset), static_cast<unsigned long long>(g.storedSize),
                        static_cast<unsigned long long>(g.rawSize));
        }
        for(uint32_t i = 0; i < h.entryCount; ++i) {
            yr::PackEntry e;
            std::memcpy(&e, b.data() + entryOff + i * sizeof(e), sizeof(e));
            std::printf("  %s %s: 영역 %u, 자리 %llu, %llu 바이트, 해시 %016llx\n",
                        uint32_t(e.type) < yr::ASSET_TYPE_COUNT ? TYPE_NAMES[uint32_t(e.type)] : "?",
                        inChars(e.pathOffset, e.pathLength) ? chars + e.pathOffset : "?", e.region,
                        static_cast<unsigned long long>(e.offset), static_cast<unsigned long long>(e.size),
                        static_cast<unsigned long long>(e.contentHash));
        }
        return true;
    }
}

int main(int argc, char** argv) {
    if(argc == 3 && std::strcmp(argv[1], "--info") == 0) { return yrpk::printInfo(argv[2]) ? 0 : 1; }
    yrpk::Args a;
    if(!yrpk::parseArgs(argc, argv, &a)) { return yrpk::usage(); }
    yr::Array<uint8_t> bytes;
    yr::Array<yr::String> deps;
    bool ok = yrpk::bake(a, &bytes, &deps);
    ok = ok && yrpk::writeFileAtomic(a.output, bytes.data(), bytes.size());
    if(ok && !a.header.empty()) {
        const yr::String text = yrpk::makeEmbedHeader(bytes, a.symbol, a.input);
        ok = yrpk::writeFileAtomic(a.header, text.data(), text.size());
        const yr::String code = yrpk::makeEmbedSource(bytes, a.symbol, a.input);
        ok = ok && yrpk::writeFileAtomic(a.source, code.data(), code.size());
    }
    if(ok && !a.depfile.empty()) {
        const yr::String text = yrpk::makeDepfile(a.output, deps);
        ok = yrpk::writeFileAtomic(a.depfile, text.data(), text.size());
    }
    if(!ok) {
        yrpk::removeFile(a.output);
        yrpk::removeFile(a.header);
        yrpk::removeFile(a.source);
        yrpk::removeFile(a.depfile);
        return 1;
    }
    return 0;
}
