// yr_imgcmp: 시험 틀(tests/gpu)이 쓴 원시 이미지 두 장(.yrimg)을 비교합니다(spec-04n G8c).
//
//   yr_imgcmp <a.yrimg> <b.yrimg> [--tol N] [--allow M] [--diff out.png] [--show K]
//
// 픽셀마다 성분 차의 최댓값을 봅니다(8비트는 정수, float 는 절댓값). --tol 은 허용 차(기본 0), --allow 는 허용 차를 넘어도 되는
// 픽셀 수(기본 0, 백엔드의 알려진 차를 받아들일 때), --show 는 허용 차를 넘은 자리를 몇 개까지 적을지(기본 5).
// --diff 는 차 이미지: 같음 검정, 허용 차 안 회색(차가 클수록 밝음), 넘음 빨강.
// 출력 한 줄: "same|within|allowed|DIFF WxH c<성분> u8|f32: differ <n>, over <tol>: <m> (allow <a>), max <d> at (x,y) a=… b=…" 와 넘은 자리들.
// 종료 코드: 0 넘은 픽셀 수가 allow 이하, 1 넘음, 2 파일·형식 오류(크기·성분 수·형이 다름 포함).
#include "yr_array.h"
#include "yr_gputest_image.h"
#include "yr_string.h"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
    struct Image {
        yr::GpuTestImageHeader h;
        yr::Array<uint8_t> bytes;

        size_t componentBytes() const { return h.type == yr::GpuTestImageHeader::TYPE_FLOAT32 ? 4 : 1; }
        double at(size_t texel, uint32_t c) const {
            const size_t i = texel * h.channels + c;
            if(h.type == yr::GpuTestImageHeader::TYPE_FLOAT32) {
                float f;
                std::memcpy(&f, &bytes[i * 4], 4);
                return f;
            }
            return bytes[i];
        }
    };

    bool load(const char* path, Image* out) {
        FILE* fp = std::fopen(path, "rb");
        if(!fp) { std::fprintf(stderr, "yr_imgcmp: cannot open %s\n", path); return false; }
        bool ok = std::fread(&out->h, sizeof(out->h), 1, fp) == 1;
        if(ok && (out->h.magic != yr::GpuTestImageHeader::MAGIC || out->h.version != yr::GpuTestImageHeader::VERSION)) {
            std::fprintf(stderr, "yr_imgcmp: %s is not a yrimg v%u\n", path, yr::GpuTestImageHeader::VERSION);
            ok = false;
        }
        if(ok && (out->h.channels < 1 || out->h.channels > 4 || out->h.type > yr::GpuTestImageHeader::TYPE_FLOAT32 || out->h.width == 0 || out->h.height == 0
                  || out->h.width > 16384 || out->h.height > 16384)) {
            std::fprintf(stderr, "yr_imgcmp: %s has a bad header\n", path);
            ok = false;
        }
        if(ok) {
            out->bytes.resize(size_t(out->h.width) * out->h.height * out->h.channels * out->componentBytes());
            ok = std::fread(out->bytes.data(), 1, out->bytes.size(), fp) == out->bytes.size();
            if(!ok) { std::fprintf(stderr, "yr_imgcmp: %s is truncated\n", path); }
        }
        std::fclose(fp);
        return ok;
    }

    void printTexel(const Image& im, size_t t) {
        for(uint32_t c = 0; c < im.h.channels; ++c) {
            if(im.h.type == yr::GpuTestImageHeader::TYPE_FLOAT32) { std::printf("%s%.9g", c ? "," : "", im.at(t, c)); }
            else { std::printf("%s%d", c ? "," : "", int(im.at(t, c))); }
        }
    }

    int usage() {
        std::fprintf(stderr, "usage: yr_imgcmp <a.yrimg> <b.yrimg> [--tol N] [--allow M] [--diff out.png] [--show K]\n");
        return 2;
    }
}

int main(int argc, char** argv) {
    const char* pathA = nullptr;
    const char* pathB = nullptr;
    const char* diffPath = nullptr;
    double tol = 0;
    long show = 5;
    long allow = 0;
    for(int i = 1; i < argc; ++i) {
        const yr::StringView s = argv[i];
        if(s == "--tol" && i + 1 < argc) { char* e = nullptr; tol = std::strtod(argv[++i], &e); if(*e || !(tol >= 0)) { return usage(); } }
        else if(s == "--allow" && i + 1 < argc) { char* e = nullptr; allow = std::strtol(argv[++i], &e, 10); if(*e || allow < 0) { return usage(); } }
        else if(s == "--diff" && i + 1 < argc) { diffPath = argv[++i]; }
        else if(s == "--show" && i + 1 < argc) { char* e = nullptr; show = std::strtol(argv[++i], &e, 10); if(*e || show < 0) { return usage(); } }
        else if(s.size() > 1 && s[0] == '-' && s[1] == '-') { return usage(); }
        else if(!pathA) { pathA = argv[i]; }
        else if(!pathB) { pathB = argv[i]; }
        else { return usage(); }
    }
    if(!pathA || !pathB) { return usage(); }

    Image a, b;
    if(!load(pathA, &a) || !load(pathB, &b)) { return 2; }
    if(a.h.width != b.h.width || a.h.height != b.h.height || a.h.channels != b.h.channels || a.h.type != b.h.type) {
        std::printf("MISMATCH %ux%u c%u t%u vs %ux%u c%u t%u\n", a.h.width, a.h.height, a.h.channels, a.h.type, b.h.width, b.h.height, b.h.channels, b.h.type);
        return 2;
    }
    const uint32_t W = a.h.width, H = a.h.height;
    const size_t n = size_t(W) * H;
    yr::Array<double> diff(n, 0.0);
    size_t differ = 0, over = 0, worst = 0;
    double maxDiff = 0;
    for(size_t t = 0; t < n; ++t) {
        double d = 0;
        for(uint32_t c = 0; c < a.h.channels; ++c) {
            const double va = a.at(t, c), vb = b.at(t, c);
            double e = std::fabs(va - vb);
            if(std::isnan(va) != std::isnan(vb)) { e = INFINITY; }
            else if(std::isnan(va)) { e = 0; }
            if(e > d) { d = e; }
        }
        diff[t] = d;
        if(d > 0) { ++differ; }
        if(d > tol) { ++over; }
        if(d > maxDiff) { maxDiff = d; worst = t; }
    }
    const bool f32 = a.h.type == yr::GpuTestImageHeader::TYPE_FLOAT32;
    const bool failed = over > size_t(allow);
    std::printf("%s %ux%u c%u %s: differ %zu, over %g: %zu (allow %ld), max %.9g", failed ? "DIFF" : over ? "allowed" : differ ? "within" : "same",
        W, H, a.h.channels, f32 ? "f32" : "u8", differ, tol, over, allow, maxDiff);
    if(differ) {
        std::printf(" at (%zu,%zu) a=", worst % W, worst / W);
        printTexel(a, worst);
        std::printf(" b=");
        printTexel(b, worst);
    }
    std::printf("\n");
    long shown = 0;
    for(size_t t = 0; t < n && shown < show; ++t) {
        if(diff[t] > tol) {
            std::printf("  (%zu,%zu) diff %.9g a=", t % W, t / W, diff[t]);
            printTexel(a, t);
            std::printf(" b=");
            printTexel(b, t);
            std::printf("\n");
            ++shown;
        }
    }

    if(diffPath) {
        yr::Array<uint8_t> rgb(n * 3, 0);
        for(size_t t = 0; t < n; ++t) {
            const double d = diff[t];
            if(d > tol) { rgb[t * 3] = 255; }
            else if(d > 0) {
                const double k = tol > 0 ? d / tol : 1.0;
                const uint8_t g = uint8_t(64 + 128 * k);
                rgb[t * 3] = rgb[t * 3 + 1] = rgb[t * 3 + 2] = g;
            }
        }
        if(!stbi_write_png(diffPath, int(W), int(H), 3, rgb.data(), int(W * 3))) {
            std::fprintf(stderr, "yr_imgcmp: cannot write %s\n", diffPath);
            return 2;
        }
    }
    return failed ? 1 : 0;
}
