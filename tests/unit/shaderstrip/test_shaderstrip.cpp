// 셰이더 블롭 따로 포함(spec-26)의 단위 시험: build.bat 이 yr_shaderc 로 구운 다 든 컨테이너(full.yrsh, 여섯 대상)와
// yr_shaderc --strip 산출(대상마다), yr_pack 굽기·--split 산출(공용 팩 + 곁 팩 vulkan·d3d12·gles3)을 읽어 맞춥니다.
//   ShaderStrip  대상마다: open OK, 남긴 블롭 바이트 = 원본, 다른 대상 hasCode false·stripped true, 머리(단계·세트·push·입력 첨부·내용 해시)
//                ·정점 입력·결합 쌍 같음, 도구(--strip) 산출과 바이트 같음, 집합(ESSL|ESSL_FETCH)·다시 벗기기(교집합), 깨진 입력·빈 집합 거절,
//                벗기지 않은 컨테이너의 남긴 집합 비트는 ShaderBlob::open 이 거절.
//   팩 나누기    공용 팩: 표지 0·SHADER 없음·셰이더 없던 영역의 압축 바이트 = 입력, 섞인 영역은 블롭만 남음. 곁 팩: 표지 = 백엔드 대상,
//                항목 = 벗긴 바이트, 내용 해시 = 벗긴 바이트의 FNV-1a 64. 셰이더 없는 팩은 바이트 그대로.
//   붙이기 짝    attachAssetPack(path, 대상): 맞음 OK, 틀림·인자 없음·다시 붙이기 = SHADER_TARGETS, 표지 없는 팩은 인자와 무관하게 OK.
//   test_shaderstrip.exe <구운 폴더> <거절 경우 수> <실제로 거절된 수>
#include "../../../src/shaders/yr_shader_strip.h"
#include "../../../src/shaders/yr_shader_blob.h"
#include "../../../src/core/yr_pack_format.h"
#include "../../../src/platform/yr_file.h"
#include "../../../src/core/yr_string.h"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace {
    int g_checks = 0, g_failed = 0;

    bool load(const yr::String& path, yr::Array<uint8_t>* out) {
        std::FILE* f = std::fopen(path.cStr(), "rb");
        if (!f) { return false; }
        out->clear();
        uint8_t buf[65536];
        for (size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) { out->insert(out->end(), buf, buf + n); }
        std::fclose(f);
        return true;
    }

    uint64_t fnv(const yr::Array<uint8_t>& b) {
        uint64_t h = 14695981039346656037ull;
        for (uint8_t c : b) { h = (h ^ c) * 1099511628211ull; }
        return h;
    }

    uint32_t bit(yr::ShaderTarget t) { return 1u << uint32_t(t); }

    bool sameBlob(const yr::ShaderBlob& a, const yr::ShaderBlob& b, yr::ShaderTarget t) {
        size_t na = 0, nb = 0;
        const void* pa = a.code(t, &na);
        const void* pb = b.code(t, &nb);
        return pa && pb && na == nb && std::memcmp(pa, pb, na) == 0;
    }

    /// 팩 표 보기(파일 바이트 위).
    struct PackView {
        yr::PackFileHeader h{};
        const yr::PackBundle* bundles = nullptr;
        const yr::PackRegion* regions = nullptr;
        const yr::PackEntry* entries = nullptr;
        const char* chars = nullptr;
        bool open(const yr::Array<uint8_t>& b) {
            if (b.size() < sizeof(h)) { return false; }
            std::memcpy(&h, b.data(), sizeof(h));
            bundles = reinterpret_cast<const yr::PackBundle*>(b.data() + sizeof(h));
            regions = reinterpret_cast<const yr::PackRegion*>(bundles + h.bundleCount);
            entries = reinterpret_cast<const yr::PackEntry*>(regions + h.regionCount);
            chars = reinterpret_cast<const char*>(entries + h.entryCount);
            return h.magic == yr::PACK_FILE_MAGIC && h.version == yr::PACK_FILE_VERSION && h.fileSize == b.size();
        }
        /// (타입, 경로) 항목, 없으면 nullptr.
        const yr::PackEntry* find(yr::AssetType t, const char* path) const {
            for (uint32_t i = 0; i < h.entryCount; ++i) {
                const yr::PackEntry& e = entries[i];
                if (e.type == t && e.pathLength == std::strlen(path) && std::memcmp(chars + e.pathOffset, path, e.pathLength) == 0) { return &e; }
            }
            return nullptr;
        }
        /// 묶음 이름의 영역(그 묶음의 첫 영역).
        const yr::PackRegion* region(const char* bundle) const {
            for (uint32_t i = 0; i < h.bundleCount; ++i) {
                if (bundles[i].nameLength == std::strlen(bundle) && std::memcmp(chars + bundles[i].nameOffset, bundle, bundles[i].nameLength) == 0) {
                    return &regions[bundles[i].firstRegion];
                }
            }
            return nullptr;
        }
    };
}
#define CHECK(...) do { ++g_checks; if (!(__VA_ARGS__)) { ++g_failed; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); } } while (0)

int main(int argc, char** argv) {
    if (argc < 4) { std::printf("usage: test_shaderstrip <dir> <refused expected> <refused actual>\n"); return 2; }
    const yr::String dir = argv[1];
    CHECK(std::strcmp(argv[2], argv[3]) == 0);   // 도구가 거절해야 하는 경우(깨진 입력·빈 집합·곁 팩 다시 나누기·모르는 백엔드)

    using yr::ShaderTarget;
    const ShaderTarget TARGETS[] = { ShaderTarget::SPIRV, ShaderTarget::GLSL, ShaderTarget::ESSL, ShaderTarget::DXBC, ShaderTarget::DXIL, ShaderTarget::WGSL };
    const char* const NAMES[] = { "spirv", "glsl", "essl", "dxbc", "dxil", "wgsl" };

    yr::Array<uint8_t> full;
    yr::ShaderBlob fb;
    CHECK(load(dir + "/full.yrsh", &full) && yr::ShaderBlob::open(full.data(), full.size(), &fb) == yr::ShaderBlob::Result::OK);
    for (ShaderTarget t : TARGETS) { CHECK(fb.hasCode(t) && !fb.stripped(t)); }
    yr::ShaderFileHeader fh;
    std::memcpy(&fh, full.data(), sizeof(fh));
    CHECK(fh.flags == 0);

    // ---- 대상 하나씩
    for (size_t k = 0; k < 6; ++k) {
        const ShaderTarget t = TARGETS[k];
        yr::Array<uint8_t> s;
        CHECK(yr::ShaderStrip::strip(full.data(), full.size(), bit(t), &s) == yr::ShaderStrip::Result::OK);
        yr::ShaderBlob sb;
        CHECK(yr::ShaderBlob::open(s.data(), s.size(), &sb) == yr::ShaderBlob::Result::OK);
        CHECK(sameBlob(fb, sb, t) && !sb.stripped(t));
        for (ShaderTarget o : TARGETS) {
            if (o != t) { CHECK(!sb.hasCode(o) && sb.stripped(o)); }
        }
        CHECK(sb.stripped(ShaderTarget::ESSL_FETCH) && !sb.hasCode(ShaderTarget::ESSL_FETCH));
        CHECK(s.size() < full.size());
        yr::ShaderFileHeader sh;
        std::memcpy(&sh, s.data(), sizeof(sh));
        CHECK(sh.magic == fh.magic && sh.version == fh.version && sh.resourceOrderHash == fh.resourceOrderHash && sh.stage == fh.stage);
        CHECK(sh.pushConstantSize == fh.pushConstantSize && sh.contentHashLow == fh.contentHashLow && sh.contentHashHigh == fh.contentHashHigh);
        CHECK(std::memcmp(sh.sets, fh.sets, sizeof(fh.sets)) == 0);
        CHECK(sh.inputAttachmentSet == fh.inputAttachmentSet && sh.inputAttachmentMask == fh.inputAttachmentMask);
        CHECK(sh.flags == (yr::SHADER_FLAG_STRIPPED | (bit(t) << yr::SHADER_FLAG_KEPT_SHIFT)));
        CHECK(sh.fileSize == s.size());
        uint32_t na = 0, nb = 0;
        const yr::ShaderVertexInput* va = fb.vertexInputs(&na);
        const yr::ShaderVertexInput* vb = sb.vertexInputs(&nb);
        CHECK(na == 2 && na == nb && std::memcmp(va, vb, na * sizeof(*va)) == 0);
        const yr::ShaderCombinedPair* ca = fb.combinedPairs(&na);
        const yr::ShaderCombinedPair* cb = sb.combinedPairs(&nb);
        CHECK(na == nb && (na == 0 || std::memcmp(ca, cb, na * sizeof(*ca)) == 0));
        // 도구(yr_shaderc --strip)의 산출과 바이트 같음, 임베드 헤더는 그 크기
        yr::Array<uint8_t> tool, header;
        CHECK(load(dir + "/" + NAMES[k] + ".yrsh", &tool) && tool == s);
        CHECK(load(dir + "/" + NAMES[k] + ".h", &header));
        const yr::String text(reinterpret_cast<const char*>(header.data()), header.size());
        CHECK(text.find(yr::StringView(("_size = " + yr::String::number(uint64_t(s.size())) + ";").cStr())) != yr::String::NPOS);
    }

    // ---- 집합·다시 벗기기·거절
    {
        yr::Array<uint8_t> s, s2;
        CHECK(yr::ShaderStrip::strip(full.data(), full.size(), bit(ShaderTarget::ESSL) | bit(ShaderTarget::ESSL_FETCH), &s) == yr::ShaderStrip::Result::OK);
        yr::ShaderBlob sb;
        CHECK(yr::ShaderBlob::open(s.data(), s.size(), &sb) == yr::ShaderBlob::Result::OK);
        CHECK(sameBlob(fb, sb, ShaderTarget::ESSL) && !sb.hasCode(ShaderTarget::ESSL_FETCH) && !sb.stripped(ShaderTarget::ESSL_FETCH));   // 원래 없음
        CHECK(sb.stripped(ShaderTarget::SPIRV) && !sb.hasCode(ShaderTarget::SPIRV));
        CHECK(yr::ShaderStrip::strip(full.data(), full.size(), bit(ShaderTarget::SPIRV) | bit(ShaderTarget::DXIL), &s) == yr::ShaderStrip::Result::OK);
        CHECK(yr::ShaderStrip::strip(s.data(), s.size(), bit(ShaderTarget::DXIL) | bit(ShaderTarget::GLSL), &s2) == yr::ShaderStrip::Result::OK);
        CHECK(yr::ShaderBlob::open(s2.data(), s2.size(), &sb) == yr::ShaderBlob::Result::OK);
        CHECK(sameBlob(fb, sb, ShaderTarget::DXIL) && !sb.hasCode(ShaderTarget::SPIRV) && !sb.hasCode(ShaderTarget::GLSL));
        CHECK(sb.stripped(ShaderTarget::GLSL) && sb.stripped(ShaderTarget::SPIRV) && !sb.stripped(ShaderTarget::DXIL));   // 교집합 DXIL
        yr::Array<uint8_t> keep = s2.clone();
        CHECK(yr::ShaderStrip::strip(full.data(), full.size(), 0, &s2) == yr::ShaderStrip::Result::BAD_TARGETS && s2 == keep);
        CHECK(yr::ShaderStrip::strip(full.data(), full.size(), 1u << yr::SHADER_TARGET_COUNT, &s2) == yr::ShaderStrip::Result::BAD_TARGETS);
        CHECK(yr::ShaderStrip::strip(full.data(), full.size() - 4, bit(ShaderTarget::SPIRV), &s2) == yr::ShaderStrip::Result::BAD_INPUT);
        yr::Array<uint8_t> bad = full.clone();
        bad[0] ^= 1;
        CHECK(yr::ShaderStrip::strip(bad.data(), bad.size(), bit(ShaderTarget::SPIRV), &s2) == yr::ShaderStrip::Result::BAD_INPUT && s2 == keep);
        // 벗김 비트 없이 남긴 집합 비트만 선 머리는 손상
        bad = full.clone();
        const uint32_t flags = bit(ShaderTarget::SPIRV) << yr::SHADER_FLAG_KEPT_SHIFT;
        std::memcpy(bad.data() + offsetof(yr::ShaderFileHeader, flags), &flags, 4);
        CHECK(yr::ShaderBlob::open(bad.data(), bad.size(), &sb) == yr::ShaderBlob::Result::CORRUPT);
    }

    // ---- 팩 나누기
    yr::Array<uint8_t> in, common, plain, plainOut;
    PackView iv, cv;
    CHECK(load(dir + "/w.yrpack", &in) && iv.open(in));
    CHECK(load(dir + "/out/w.yrpack", &common) && cv.open(common));
    CHECK(iv.h.shaderTargets == 0 && cv.h.shaderTargets == 0);
    CHECK(cv.h.entryCount == 2 && !cv.find(yr::AssetType::SHADER, "s") && !cv.find(yr::AssetType::SHADER, "t"));
    CHECK(cv.find(yr::AssetType::BLOB, "a") && cv.find(yr::AssetType::BLOB, "b"));
    CHECK(cv.region("mix") && cv.region("raw") && !cv.region("sh"));   // 셰이더만 든 묶음은 없어짐
    {
        const yr::PackRegion* a = iv.region("raw");
        const yr::PackRegion* b = cv.region("raw");
        CHECK(a && b && a->storedSize == b->storedSize && a->codec == b->codec &&
              std::memcmp(in.data() + a->offset, common.data() + b->offset, size_t(a->storedSize)) == 0);   // 셰이더 없던 영역은 압축 바이트 그대로
        CHECK(cv.region("mix")->codec == yr::PackCodec::ZSTD);
        const yr::PackEntry* ea = iv.find(yr::AssetType::BLOB, "a");
        const yr::PackEntry* eb = cv.find(yr::AssetType::BLOB, "a");
        CHECK(ea && eb && ea->contentHash == eb->contentHash && ea->size == eb->size);
    }
    CHECK(load(dir + "/plain.yrpack", &plain) && load(dir + "/out/plain.yrpack", &plainOut) && plain == plainOut);

    struct Side {
        const char* name;
        uint32_t targets;
    };
    const Side SIDES[] = { { "vulkan", bit(ShaderTarget::SPIRV) }, { "d3d12", bit(ShaderTarget::DXIL) },
                           { "gles3", bit(ShaderTarget::ESSL) | bit(ShaderTarget::ESSL_FETCH) } };
    yr::Array<uint8_t> spirvOnly;
    CHECK(load(dir + "/spirv.yrsh", &spirvOnly));
    for (const Side& side : SIDES) {
        yr::Array<uint8_t> b;
        PackView sv;
        CHECK(load(dir + "/out/w.shaders." + side.name + ".yrpack", &b) && sv.open(b));
        CHECK(sv.h.shaderTargets == side.targets && sv.h.entryCount == 2);
        CHECK(!sv.find(yr::AssetType::BLOB, "a") && !sv.find(yr::AssetType::BLOB, "b"));
        CHECK(sv.region("mix") && sv.region("sh") && sv.region("mix")->codec == yr::PackCodec::ZSTD && sv.region("sh")->codec == yr::PackCodec::LZ4);
        yr::Array<uint8_t> want;
        CHECK(yr::ShaderStrip::strip(full.data(), full.size(), side.targets, &want) == yr::ShaderStrip::Result::OK);
        const yr::PackEntry* e = sv.find(yr::AssetType::SHADER, "s");
        CHECK(e && e->size == want.size() && e->contentHash == fnv(want));
        const yr::PackEntry* e2 = sv.find(yr::AssetType::SHADER, "t");   // 이미 spirv 만 든 컨테이너: 다른 백엔드면 블롭 없는 빈 컨테이너
        yr::Array<uint8_t> want2;
        CHECK(yr::ShaderStrip::strip(spirvOnly.data(), spirvOnly.size(), side.targets, &want2) == yr::ShaderStrip::Result::OK);
        CHECK(e2 && e2->size == want2.size() && e2->contentHash == fnv(want2));
    }

    // ---- 붙이기 짝(이 프로세스에서 붙인 팩은 떼지 않으므로 차례대로)
    const yr::String d12 = dir + "/out/w.shaders.d3d12.yrpack", vk = dir + "/out/w.shaders.vulkan.yrpack", gl = dir + "/out/w.shaders.gles3.yrpack";
    CHECK(!yr::attachAssetPack(d12.cStr()) && yr::lastAssetReason() == yr::AssetReason::SHADER_TARGETS);
    CHECK(!yr::attachAssetPack(d12.cStr(), bit(ShaderTarget::SPIRV)) && yr::lastAssetReason() == yr::AssetReason::SHADER_TARGETS);
    CHECK(!yr::attachAssetPack(gl.cStr(), bit(ShaderTarget::WGSL)) && yr::lastAssetReason() == yr::AssetReason::SHADER_TARGETS);
    CHECK(yr::attachAssetPack((dir + "/out/w.yrpack").cStr(), bit(ShaderTarget::SPIRV)) && yr::lastAssetReason() == yr::AssetReason::NONE);
    CHECK(yr::attachAssetPack(vk.cStr(), bit(ShaderTarget::SPIRV)) && yr::lastAssetReason() == yr::AssetReason::NONE);
    CHECK(!yr::reattachAssetPack(vk.cStr(), nullptr) && yr::lastAssetReason() == yr::AssetReason::SHADER_TARGETS);
    {
        yr::Array<uint8_t> got = yr::readAsset(yr::AssetType::SHADER, "s");
        yr::ShaderBlob sb;
        CHECK(yr::ShaderBlob::open(got.data(), got.size(), &sb) == yr::ShaderBlob::Result::OK && sameBlob(fb, sb, ShaderTarget::SPIRV));
        CHECK(!sb.hasCode(ShaderTarget::DXIL) && sb.stripped(ShaderTarget::DXIL));
        CHECK(yr::readAsset(yr::AssetType::BLOB, "a").size() > 0);
    }
    // 메모리 팩(임베드)은 곁 팩을 받지 않음
    {
        yr::Array<uint8_t> b;
        CHECK(load(vk, &b));
        CHECK(!yr::attachAssetPack(b.data(), b.size()) && yr::lastAssetReason() == yr::AssetReason::SHADER_TARGETS);
    }
    // gles3 곁 팩은 ESSL 만 원하는 쪽(WebGL)도 받음(표지가 원하는 대상을 다 담음)
    CHECK(yr::attachAssetPack(gl.cStr(), bit(ShaderTarget::ESSL)));

    std::printf("shaderstrip: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
