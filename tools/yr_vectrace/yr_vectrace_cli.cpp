// yr_vectrace: 비트맵을 벡터 윤곽으로 따서 SVG 로 냅니다(spec-43 VT, 1단 win CLI). 핵심은 core/yr_vectrace.h.
//
//   yr_vectrace [옵션] <입력...> -o <출력 폴더>
//     --smooth F      매끄러움 0~1(기본 0.5). 세부 값을 주지 않으면 이것에서 정함
//     --threshold N   문턱 밝기 0~255(기본 자동 Otsu)
//     --min-area N    이보다 작은 얼룩·구멍(픽셀²)을 버림(기본 smooth² × 64)
//     --invert        밝은 쪽을 전경으로
//     --fit-tol F     곡선 맞춤 허용 오차(픽셀, 기본 0.2 + 0.6 × smooth)
//     --corner F      모서리 문턱 각(도, 기본 30 + 50 × smooth)
//     --passes N      맞춤 전 다듬기 횟수(기본 round(4 × smooth))
//     --quad          2차 베지어로(TrueType 용), 기본은 3차
//     --line          맞춤 없이 원 픽셀 계단 다각형
//     --png           따 낸 윤곽을 다시 래스터한 PNG 도 냄(검정 + 알파 = 덮인 면적)
//     --gray          PNG 를 회색조로(흰 바탕 검은 그림, 원본과 견주기 좋음)
//     --scale F       PNG 배율(기본 1), --size W 는 목표 가로(세로는 비율대로). 둘 다 --png 를 켬
//
// 입력은 stb_image 가 읽는 것(PNG·JPG·BMP·TGA 등). 출력은 <출력 폴더>/<입력 이름(확장자 뺌)>.svg(·.png).
// 파일마다 한 줄: "<입력> -> <출력>: WxH thr T, contours N (holes H), segments S, bytes B, ms M"(+ PNG 줄 "…: WxH, raster ms M").
// 종료 코드: 0 모두 성공, 1 하나라도 실패, 2 명령줄 오류.
#include "yr_string.h"
#include "yr_time.h"
#include "yr_vectrace.h"

#if defined(_MSC_VER)
#pragma warning(push, 0)
#endif
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#include <stb_image.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <system_error>

int main(int argc, char** argv) {
    yr::TraceParams params;
    const char* outDir = nullptr;
    yr::Array<const char*> inputs;
    bool png = false;
    bool gray = false;
    double scale = 1.0;
    int targetWidth = 0;
    for(int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        const bool hasValue = i + 1 < argc;
        if(std::strcmp(a, "--smooth") == 0 && hasValue) { params.smooth = float(std::atof(argv[++i])); }
        else if(std::strcmp(a, "--threshold") == 0 && hasValue) { params.threshold = std::atoi(argv[++i]); }
        else if(std::strcmp(a, "--min-area") == 0 && hasValue) { params.minArea = std::atoi(argv[++i]); }
        else if(std::strcmp(a, "--invert") == 0) { params.invert = true; }
        else if(std::strcmp(a, "--fit-tol") == 0 && hasValue) { params.fitTolerance = float(std::atof(argv[++i])); }
        else if(std::strcmp(a, "--corner") == 0 && hasValue) { params.cornerAngle = float(std::atof(argv[++i])); }
        else if(std::strcmp(a, "--passes") == 0 && hasValue) { params.smoothPasses = std::atoi(argv[++i]); }
        else if(std::strcmp(a, "--quad") == 0) { params.curve = yr::SegmentKind::QUAD; }
        else if(std::strcmp(a, "--line") == 0) { params.curve = yr::SegmentKind::LINE; }
        else if(std::strcmp(a, "--png") == 0) { png = true; }
        else if(std::strcmp(a, "--gray") == 0) { png = true; gray = true; }
        else if(std::strcmp(a, "--scale") == 0 && hasValue) { png = true; scale = std::atof(argv[++i]); }
        else if(std::strcmp(a, "--size") == 0 && hasValue) { png = true; targetWidth = std::atoi(argv[++i]); }
        else if(std::strcmp(a, "-o") == 0 && hasValue) { outDir = argv[++i]; }
        else if(a[0] == '-') {
            std::fprintf(stderr, "모르는 옵션 또는 값 없음: %s\n", a);
            return 2;
        }
        else { inputs.pushBack(a); }
    }
    if(inputs.empty() || outDir == nullptr) {
        std::fprintf(stderr, "usage: yr_vectrace [--smooth F] [--threshold N] [--min-area N] [--invert] [--fit-tol F] [--corner F] [--passes N] [--quad|--line] [--png|--gray] [--scale F|--size W] <input...> -o <out dir>\n");
        return 2;
    }
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(outDir), ec);
    if(ec) {
        std::fprintf(stderr, "출력 폴더를 만들 수 없음: %s\n", outDir);
        return 2;
    }

    yr::VectorTracer tracer;
    yr::TraceResult result;
    yr::String svg;
    yr::Array<uint8_t> coverage;
    yr::Array<uint8_t> pngBytes;
    int failed = 0;
    for(size_t fi = 0; fi < inputs.size(); ++fi) {
        const char* inPath = inputs[fi];
        int w = 0;
        int h = 0;
        int comp = 0;
        stbi_uc* pixels = stbi_load(inPath, &w, &h, &comp, 4);
        if(pixels == nullptr) {
            std::fprintf(stderr, "%s: 읽을 수 없음(%s)\n", inPath, stbi_failure_reason());
            ++failed;
            continue;
        }
        const yr::TimePoint t0 = yr::TimePoint::now();
        const bool ok = tracer.trace(pixels, uint32_t(w), uint32_t(h), params, &result);
        stbi_image_free(pixels);
        if(!ok) {
            std::fprintf(stderr, "%s: 따기 실패\n", inPath);
            ++failed;
            continue;
        }
        result.writeSvg(&svg);
        const double ms = (yr::TimePoint::now() - t0).seconds() * 1000.0;

        // 이름: 마지막 / 또는 \ 뒤, 마지막 . 앞.
        const char* base = inPath;
        for(const char* p = inPath; *p != 0; ++p) {
            if(*p == '/' || *p == '\\') { base = p + 1; }
        }
        const char* dot = nullptr;
        for(const char* p = base; *p != 0; ++p) {
            if(*p == '.') { dot = p; }
        }
        yr::String outPath(outDir);
        if(!outPath.empty() && outPath.back() != '/' && outPath.back() != '\\') { outPath += "/"; }
        outPath.append(base, dot != nullptr ? size_t(dot - base) : std::strlen(base));
        outPath += ".svg";

        FILE* fp = std::fopen(outPath.cStr(), "wb");
        const bool written = fp != nullptr && std::fwrite(svg.data(), 1, svg.size(), fp) == svg.size();
        if(fp != nullptr && std::fclose(fp) != 0) { ++failed; }
        if(!written) {
            std::fprintf(stderr, "%s: 쓸 수 없음\n", outPath.cStr());
            ++failed;
            continue;
        }

        size_t holes = 0;
        size_t segments = 0;
        for(size_t ci = 0; ci < result.contours.size(); ++ci) {
            holes += result.contours[ci].hole ? 1 : 0;
            segments += result.contours[ci].segments.size();
        }
        std::printf("%s -> %s: %dx%d thr %d, contours %zu (holes %zu), segments %zu, bytes %zu, ms %.2f\n",
                    inPath, outPath.cStr(), w, h, int(result.threshold), result.contours.size(), holes, segments, svg.size(), ms);

        if(!png) { continue; }
        uint32_t rw = uint32_t(double(w) * scale + 0.5);
        uint32_t rh = uint32_t(double(h) * scale + 0.5);
        if(targetWidth > 0) {
            rw = uint32_t(targetWidth);
            rh = uint32_t(double(h) * double(targetWidth) / double(w) + 0.5);
        }
        if(rw == 0) { rw = 1; }
        if(rh == 0) { rh = 1; }
        const yr::TimePoint t1 = yr::TimePoint::now();
        if(!result.rasterize(rw, rh, &coverage)) {
            std::fprintf(stderr, "%s: 래스터 실패\n", inPath);
            ++failed;
            continue;
        }
        const double rasterMs = (yr::TimePoint::now() - t1).seconds() * 1000.0;
        // 회색조(흰 바탕 검은 그림) 또는 검정 + 알파.
        pngBytes.resize(size_t(rw) * rh * (gray ? 1 : 4));
        for(size_t i = 0; i < coverage.size(); ++i) {
            if(gray) { pngBytes[i] = uint8_t(255 - coverage[i]); }
            else {
                pngBytes[i * 4] = 0;
                pngBytes[i * 4 + 1] = 0;
                pngBytes[i * 4 + 2] = 0;
                pngBytes[i * 4 + 3] = coverage[i];
            }
        }
        outPath.resize(outPath.size() - 4);
        outPath += ".png";
        const int channels = gray ? 1 : 4;
        if(!stbi_write_png(outPath.cStr(), int(rw), int(rh), channels, pngBytes.data(), int(rw) * channels)) {
            std::fprintf(stderr, "%s: 쓸 수 없음\n", outPath.cStr());
            ++failed;
            continue;
        }
        std::printf("%s -> %s: %ux%u, raster ms %.2f\n", inPath, outPath.cStr(), rw, rh, rasterMs);
    }
    return failed == 0 ? 0 : 1;
}
