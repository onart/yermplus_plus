// yr_shaderc: Vulkan GLSL 원본 하나를 구운 셰이더 컨테이너(.yrsh)로 만듭니다.
//
//   yr_shaderc <원본> -o <out.yrsh> [--header <out_yrsh.h> --symbol <이름>] [--depfile <out.d>]
//              [-I <폴더>]... [--targets spirv,glsl,essl,dxbc,dxil,wgsl,essl_fetch] [-v]
//   yr_shaderc --info <file.yrsh>
//   yr_shaderc --extract <대상> <file.yrsh> <출력 파일>
//   yr_shaderc --strip <in.yrsh> --targets <대상,...> -o <out.yrsh> [--header <h> --source <cpp> --symbol <이름>]
//       구운 컨테이너에서 그 대상들의 블롭만 남깁니다(spec-26 — Release·내보내기 판의 백엔드별 배열, src/shaders/yr_shader_strip.h).
//
// 단계는 확장자로 정합니다. --targets 를 빼면 이 호스트에서 만들 수 있는 대상 전부입니다.
// 원본이 쓰는 기능으로 못 가는 대상과 #pragma yr_backends 로 뺀 대상은 블롭 없이 둡니다(-v 로 이유 출력).
// 실패하면 산출물(.yrsh·헤더·depfile)을 지우고 1 로 끝납니다. 스킵 판단은 빌드 시스템(CMake DEPFILE)만 합니다.

#include <cstdio>
#include <cstring>

#include "yr_shaderc_compile.h"
#include "yr_shaderc_container.h"
#include "yr_shaderc_layout.h"
#include "yr_shaderc_targets.h"
#include "yr_shader_strip.h"

namespace {

    struct Args {
        yr::String input;
        yr::String output;
        yr::String header;
        yr::String source;
        yr::String symbol;
        yr::String depfile;
        yr::Array<yr::DeepCopyString> includeDirs;
        bool hasTargets = false;
        uint32_t targetMask = 0;
        bool verbose = false;
    };

    int usage() {
        std::fprintf(stderr,
                     "yr_shaderc <원본> -o <out.yrsh> [--header <h> --source <cpp> --symbol <이름>] [--depfile <d>] [-I <폴더>]...\n"
                     "           [--targets spirv,glsl,essl,dxbc,dxil,wgsl,essl_fetch] [-v]\n"
                     "yr_shaderc --info <file.yrsh>\n"
                     "yr_shaderc --extract <대상> <file.yrsh> <출력>\n"
                     "yr_shaderc --strip <in.yrsh> --targets <대상,...> -o <out.yrsh> [--header <h> --source <cpp> --symbol <이름>]\n");
        return 2;
    }

    bool parseTargets(const yr::String& list, uint32_t* mask) {
        *mask = 0;
        yr::String token;
        for(size_t i = 0; i <= list.size(); ++i) {
            if(i == list.size() || list[i] == ',') {
                if(!token.empty()) {
                    yr::ShaderTarget t;
                    if(!yrsc::targetFromName(token, &t)) {
                        std::fprintf(stderr, "yr_shaderc: 모르는 대상 '%s'\n", token.cStr());
                        return false;
                    }
                    *mask |= 1u << static_cast<uint32_t>(t);
                }
                token.clear();
            }
            else { token += list[i]; }
        }
        return true;
    }

    bool parseArgs(int argc, char** argv, Args* a) {
        for(int i = 1; i < argc; ++i) {
            yr::String s = argv[i];
            auto next = [&](yr::String* v) {
                if(i + 1 >= argc) {
                    std::fprintf(stderr, "yr_shaderc: %s 뒤에 값이 없습니다.\n", s.cStr());
                    return false;
                }
                *v = argv[++i];
                return true;
            };
            if(s == "-o") { if(!next(&a->output)) { return false; } }
            else if(s == "--header") { if(!next(&a->header)) { return false; } }
            else if(s == "--source") { if(!next(&a->source)) { return false; } }
            else if(s == "--symbol") { if(!next(&a->symbol)) { return false; } }
            else if(s == "--depfile") { if(!next(&a->depfile)) { return false; } }
            else if(s == "-I") {
                yr::String d;
                if(!next(&d)) { return false; }
                a->includeDirs.pushBack(std::move(d));
            }
            else if(s == "--targets") {
                yr::String list;
                if(!next(&list) || !parseTargets(list, &a->targetMask)) { return false; }
                a->hasTargets = true;
            }
            else if(s == "-v") { a->verbose = true; }
            else if(!s.empty() && s[0] == '-') {
                std::fprintf(stderr, "yr_shaderc: 모르는 옵션 %s\n", s.cStr());
                return false;
            }
            else if(a->input.empty()) { a->input = std::move(s); }
            else {
                std::fprintf(stderr, "yr_shaderc: 원본은 하나만 받습니다(%s).\n", s.cStr());
                return false;
            }
        }
        if(a->input.empty() || a->output.empty()) { return false; }
        if(a->header.empty() != a->symbol.empty() || a->header.empty() != a->source.empty()) {
            std::fprintf(stderr, "yr_shaderc: --header·--source·--symbol 은 함께 줍니다.\n");
            return false;
        }
        return true;
    }

    bool run(const Args& a) {
        yrsc::CompileInput in;
        in.path = a.input.clone();
        in.includeDirs = a.includeDirs.clone();
        if(!yrsc::stageFromPath(a.input, &in.stage)) {
            std::fprintf(stderr, "%s: 확장자로 단계를 알 수 없습니다(.vert .frag .geom .tesc .tese .comp).\n", a.input.cStr());
            return false;
        }

        uint32_t requested = a.hasTargets ? a.targetMask : yrsc::hostTargets();
        if(requested & ~yrsc::hostTargets()) {
            std::fprintf(stderr, "%s: 이 호스트에서 만들 수 없는 대상을 요청했습니다(D3D 는 Windows 만).\n", a.input.cStr());
            return false;
        }

        yrsc::CompileOutput compiled;
        if(!yrsc::compileGlsl(in, &compiled)) { return false; }
        if(compiled.hasInputAttachments && !yrsc::fixInputAttachmentBinding(a.input, &compiled.spirv)) { return false; }
        yrsc::Layout layout;
        if(!yrsc::reflectLayout(a.input, compiled.spirv, in.stage, &layout, true, compiled.textureTable)) { return false; }
        layout.comparisonSetMask = compiled.comparisonSetMask;
        if(!yrsc::applyDepthLoads(a.input, compiled.depthLoads, &layout)) { return false; }

        // 입력 첨부를 쓰면 텍스처 판(Vulkan 밖 블롭)과 fetch 판(ESSL_FETCH)을 따로 컴파일합니다. 텍스처 판의 레이아웃은 Vulkan 판과 같아야 합니다.
        yrsc::CompileOutput textured, fetched;
        yrsc::Layout texturedLayout, fetchedLayout;
        if(compiled.hasInputAttachments) {
            yrsc::CompileInput tin = in;
            tin.variant = yrsc::InputVariant::TEXTURE;
            if(!yrsc::compileGlsl(tin, &textured) || !yrsc::fixInputAttachmentBinding(a.input, &textured.spirv) ||
               !yrsc::reflectLayout(a.input, textured.spirv, in.stage, &texturedLayout, true, textured.textureTable)) {
                std::fprintf(stderr, "%s: 입력 첨부의 텍스처 판을 만들지 못했습니다.\n", a.input.cStr());
                return false;
            }
            texturedLayout.comparisonSetMask = textured.comparisonSetMask;
            if(!yrsc::applyDepthLoads(a.input, textured.depthLoads, &texturedLayout)) { return false; }
            if(std::memcmp(texturedLayout.sets, layout.sets, sizeof(layout.sets)) != 0) {
                std::fprintf(stderr, "%s: 입력 첨부의 텍스처 판과 Vulkan 판의 레이아웃이 다릅니다(도구 버그).\n", a.input.cStr());
                return false;
            }
            yrsc::CompileInput fin = in;
            fin.variant = yrsc::InputVariant::FETCH;
            // 깊이 입력도 fetch 판을 만듭니다(ESSL_FETCH 가 GL_ARM_shader_framebuffer_fetch_depth_stencil 도 요구 — 없는 기기는 그 사슬이 폴백).
            // 다중 표본 입력 판(#pragma yr_input_multisample)의 fetch 판은 아직 굽지 않습니다 — ESSL 300 의 gl_SampleID 는 OES_sample_variables
            // 확장이 있어야 해 GLES fetch 길(spec-04q G9c-c)에서 넣음. 그때까지 GLES 는 사슬 MSAA 거짓.
            if(!compiled.inputMultisample &&
               (!yrsc::compileGlsl(fin, &fetched) || !yrsc::reflectLayout(a.input, fetched.spirv, in.stage, &fetchedLayout, false, fetched.textureTable))) {
                std::fprintf(stderr, "%s: 입력 첨부의 fetch 판을 만들지 못했습니다.\n", a.input.cStr());
                return false;
            }
        }

        yr::Array<yr::String> why;
        uint32_t mask = requested & yrsc::supportedTargets(layout, &why);
        if(compiled.hasBackendPragma) {
            for(uint32_t t = 0; t < yr::SHADER_TARGET_COUNT; ++t) {
                if((mask & (1u << t)) && !(compiled.pragmaTargetMask & (1u << t))) {
                    why.pushBack(yr::String(yrsc::targetName(static_cast<yr::ShaderTarget>(t))) + " 없음: #pragma yr_backends 로 뺌");
                }
            }
            mask &= compiled.pragmaTargetMask;
        }
        // ray query 셰이더(#pragma yr_ray_query): SPIR-V 1.4·DXIL SM 6.5 만 굽습니다(spec-09a RT0 결정 2 — D3D11(FXC)·GL·GLES·WebGPU 는 뺌).
        if(compiled.rayQuery) {
            const uint32_t keep = (1u << static_cast<uint32_t>(yr::ShaderTarget::SPIRV)) | (1u << static_cast<uint32_t>(yr::ShaderTarget::DXIL));
            for(uint32_t t = 0; t < yr::SHADER_TARGET_COUNT; ++t) {
                if((mask & (1u << t)) && !(keep & (1u << t))) {
                    why.pushBack(yr::String(yrsc::targetName(static_cast<yr::ShaderTarget>(t))) + " 없음: #pragma yr_ray_query(SPIR-V·DXIL 만)");
                }
            }
            mask &= keep;
        }
        else if(yrsc::usesType(layout, yr::ShaderResourceType::ACCELERATION_STRUCTURE)) {
            std::fprintf(stderr, "%s: 가속 구조는 ray query 셰이더에서만 씁니다(#pragma yr_ray_query).\n", a.input.cStr());
            return false;
        }
        // 자원 표 판(#pragma yr_texture_table, spec-34 IBc): SPIR-V·DXIL 만 굽습니다(축 8 — 그 밖의 백엔드는 세트 판 셰이더를 따로 둠).
        if(compiled.textureTable) {
            const uint32_t keep = (1u << static_cast<uint32_t>(yr::ShaderTarget::SPIRV)) | (1u << static_cast<uint32_t>(yr::ShaderTarget::DXIL));
            for(uint32_t t = 0; t < yr::SHADER_TARGET_COUNT; ++t) {
                if((mask & (1u << t)) && !(keep & (1u << t))) {
                    why.pushBack(yr::String(yrsc::targetName(static_cast<yr::ShaderTarget>(t))) + " 없음: #pragma yr_texture_table(SPIR-V·DXIL 만)");
                }
            }
            mask &= keep;
        }
        // 다중 표본 입력 판(#pragma yr_input_multisample, spec-04q G9c): ESSL 텍스처 판은 다중 표본 텍스처가 없어(ES 3.0) 굽지 않습니다 —
        // GLES 는 fetch 판(ESSL_FETCH)만, WebGL2 는 사슬 MSAA 가 없음.
        if(compiled.inputMultisample && (mask & (1u << static_cast<uint32_t>(yr::ShaderTarget::ESSL)))) {
            why.pushBack(yr::String(yrsc::targetName(yr::ShaderTarget::ESSL)) + " 없음: #pragma yr_input_multisample(ES 3.0 에 다중 표본 텍스처 없음)");
            mask &= ~(1u << static_cast<uint32_t>(yr::ShaderTarget::ESSL));
        }
        if(compiled.inputMultisample && (mask & (1u << static_cast<uint32_t>(yr::ShaderTarget::ESSL_FETCH)))) {   // 위 fetch 판 주석(G9c-c)
            why.pushBack(yr::String(yrsc::targetName(yr::ShaderTarget::ESSL_FETCH)) + " 없음: #pragma yr_input_multisample(GLES fetch 길은 G9c-c)");
            mask &= ~(1u << static_cast<uint32_t>(yr::ShaderTarget::ESSL_FETCH));
        }
        if(compiled.rayQuery && compiled.inputMultisample) {
            std::fprintf(stderr, "%s: #pragma yr_ray_query 와 yr_input_multisample 은 함께 쓰지 않습니다.\n", a.input.cStr());
            return false;
        }
        if(a.verbose) {
            for(const yr::String& w : why) { std::printf("%s: %s\n", a.input.cStr(), w.cStr()); }
        }

        yrsc::TargetSources sources;
        sources.vulkan = &compiled.spirv;
        sources.texture = compiled.hasInputAttachments ? &textured.spirv : &compiled.spirv;
        sources.textureLayout = compiled.hasInputAttachments ? &texturedLayout : &layout;
        const bool fetchable = compiled.hasInputAttachments && !compiled.inputMultisample;
        sources.fetch = fetchable ? &fetched.spirv : nullptr;
        sources.fetchLayout = fetchable ? &fetchedLayout : nullptr;
        sources.inputAttachmentMask = compiled.inputAttachmentMask;
        sources.rayQuery = compiled.rayQuery;
        yrsc::TargetBlobs blobs;
        if(!yrsc::buildTargets(a.input, sources, mask, &blobs)) { return false; }
        yr::Array<uint8_t> bytes = yrsc::buildContainer(*sources.textureLayout, blobs, compiled.contentHash, compiled.inputAttachmentSet,
                                                          compiled.inputAttachmentMask, (compiled.rayQuery ? yr::SHADER_FLAG_RAY_QUERY : 0u)
                                                              | (compiled.inputMultisample ? yr::SHADER_FLAG_INPUT_MULTISAMPLE : 0u));

        if(!yrsc::writeFileAtomic(a.output, bytes.data(), bytes.size())) { return false; }
        if(!a.header.empty()) {
            yr::String text = yrsc::makeEmbedHeader(bytes, a.symbol, a.input);
            if(!yrsc::writeFileAtomic(a.header, text.data(), text.size())) { return false; }
            yr::String code = yrsc::makeEmbedSource(bytes, a.symbol, a.input);
            if(!yrsc::writeFileAtomic(a.source, code.data(), code.size())) { return false; }
        }
        if(!a.depfile.empty()) {
            yr::String text = yrsc::makeDepfile(a.output, compiled.dependencies);
            if(!yrsc::writeFileAtomic(a.depfile, text.data(), text.size())) { return false; }
        }
        if(a.verbose) {
            std::printf("%s: %zu 바이트,", a.output.cStr(), bytes.size());
            for(uint32_t t = 0; t < yr::SHADER_TARGET_COUNT; ++t) {
                if(blobs.mask & (1u << t)) { std::printf(" %s", yrsc::targetName(static_cast<yr::ShaderTarget>(t))); }
            }
            std::printf("\n");
        }
        return true;
    }
}

namespace {

    /// --strip: 구운 컨테이너에서 대상 집합만 남긴 컨테이너(spec-26 축 3 — 컴파일 없음, yr::ShaderStrip)와 그 임베드 헤더·바이트 .cpp.
    int strip(int argc, char** argv) {
        yr::String input, output, header, source, symbol;
        uint32_t targets = 0;
        bool hasTargets = false;
        for(int i = 2; i < argc; ++i) {
            yr::String s = argv[i];
            yr::String* v = s == "-o" ? &output : s == "--header" ? &header : s == "--source" ? &source : s == "--symbol" ? &symbol : nullptr;
            if(v || s == "--targets") {
                if(i + 1 >= argc) {
                    std::fprintf(stderr, "yr_shaderc --strip: %s 뒤에 값이 없습니다.\n", s.cStr());
                    return usage();
                }
                if(v) { *v = argv[++i]; }
                else if(!parseTargets(argv[++i], &targets)) { return usage(); }
                else { hasTargets = true; }
            }
            else if(!s.empty() && s[0] == '-') {
                std::fprintf(stderr, "yr_shaderc --strip: 모르는 옵션 %s\n", s.cStr());
                return usage();
            }
            else if(input.empty()) { input = std::move(s); }
            else {
                std::fprintf(stderr, "yr_shaderc --strip: 입력은 하나만 받습니다(%s).\n", s.cStr());
                return usage();
            }
        }
        if(input.empty() || output.empty() || !hasTargets || header.empty() != symbol.empty() || header.empty() != source.empty()) { return usage(); }

        yr::Array<uint8_t> in;
        {
            std::FILE* f = std::fopen(input.cStr(), "rb");
            if(!f) {
                std::fprintf(stderr, "%s: 읽을 수 없습니다.\n", input.cStr());
                return 1;
            }
            uint8_t buf[65536];
            for(size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) { in.insert(in.end(), buf, buf + n); }
            std::fclose(f);
        }
        yr::Array<uint8_t> bytes;
        const yr::ShaderStrip::Result r = yr::ShaderStrip::strip(in.data(), in.size(), targets, &bytes);
        if(r != yr::ShaderStrip::Result::OK) {
            std::fprintf(stderr, "%s: 벗기지 못했습니다(%s).\n", input.cStr(),
                         r == yr::ShaderStrip::Result::BAD_INPUT ? "컨테이너가 아니거나 형식이 맞지 않음" : "대상 집합이 비었거나 범위 밖");
            return 1;
        }
        bool ok = yrsc::writeFileAtomic(output, bytes.data(), bytes.size());
        if(ok && !header.empty()) {
            const yr::String text = yrsc::makeEmbedHeader(bytes, symbol, input);
            ok = yrsc::writeFileAtomic(header, text.data(), text.size());
            const yr::String code = yrsc::makeEmbedSource(bytes, symbol, input);
            ok = ok && yrsc::writeFileAtomic(source, code.data(), code.size());
        }
        if(!ok) {
            yrsc::removeFile(output);
            yrsc::removeFile(header);
            yrsc::removeFile(source);
            return 1;
        }
        return 0;
    }
}

int main(int argc, char** argv) {
    if(argc >= 2 && std::strcmp(argv[1], "--strip") == 0) { return strip(argc, argv); }
    if(argc >= 3 && std::strcmp(argv[1], "--info") == 0) {
        return yrsc::printContainer(argv[2]) ? 0 : 1;
    }
    if(argc >= 5 && std::strcmp(argv[1], "--extract") == 0) {
        yr::ShaderTarget t;
        if(!yrsc::targetFromName(argv[2], &t)) { return usage(); }
        return yrsc::extractBlob(argv[3], t, argv[4]) ? 0 : 1;
    }

    Args a;
    if(!parseArgs(argc, argv, &a)) { return usage(); }

    yrsc::armAbortCleanup({ a.output.clone(), a.header.clone(), a.source.clone(), a.depfile.clone() });
    yrsc::setAbortContext(a.input);
    yrsc::initializeCompiler();
    bool ok = run(a);
    yrsc::finalizeCompiler();
    if(!ok) {
        yrsc::removeFile(a.output);
        yrsc::removeFile(a.header);
        yrsc::removeFile(a.source);
        yrsc::removeFile(a.depfile);
        return 1;
    }
    return 0;
}
