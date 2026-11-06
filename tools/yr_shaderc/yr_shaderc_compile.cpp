#include "yr_shaderc_compile.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>

#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <glslang/MachineIndependent/localintermediate.h>
#include <SPIRV/GlslangToSpv.h>
#include <spirv-tools/libspirv.hpp>

namespace fs = std::filesystem;

namespace yrsc {

    namespace {

        constexpr uint64_t FNV64_OFFSET = 14695981039346656037ull;
        constexpr uint64_t FNV64_PRIME = 1099511628211ull;

        void hashBytes(uint64_t* h, const std::string& s) {
            for(unsigned char c : s) { *h = (*h ^ c) * FNV64_PRIME; }
        }

        bool readText(const fs::path& path, std::string* out) {
            std::ifstream f(path, std::ios::binary);
            if(!f) { return false; }
            std::ostringstream ss;
            ss << f.rdbuf();
            *out = ss.str();
            return true;
        }

        std::string normalPath(const fs::path& p) {
            return fs::absolute(p).lexically_normal().generic_string();
        }

        EShLanguage toGlslang(yr::ShaderStage stage) {
            if(stage == yr::ShaderStage::VERTEX) { return EShLangVertex; }
            if(stage == yr::ShaderStage::FRAGMENT) { return EShLangFragment; }
            if(stage == yr::ShaderStage::GEOMETRY) { return EShLangGeometry; }
            if(stage == yr::ShaderStage::TESS_CONTROL) { return EShLangTessControl; }
            if(stage == yr::ShaderStage::TESS_EVALUATION) { return EShLangTessEvaluation; }
            if(stage == yr::ShaderStage::COMPUTE) { return EShLangCompute; }
            return EShLangVertex;
        }

        /// include 를 원본 폴더 → -I 폴더 순으로 찾습니다. record 가 켜져 있으면 의존성과 해시에 넣습니다.
        class Includer : public glslang::TShader::Includer {
        public:
            Includer(const std::vector<std::string>& dirs, CompileOutput* out, bool record)
                : dirs_(dirs), out_(out), record_(record) {}

            IncludeResult* includeLocal(const char* headerName, const char* includerName, size_t) override {
                fs::path base = fs::path(includerName).parent_path();
                if(IncludeResult* r = tryOpen(base / headerName)) { return r; }
                return includeSystem(headerName, includerName, 0);
            }

            IncludeResult* includeSystem(const char* headerName, const char*, size_t) override {
                for(const std::string& d : dirs_) {
                    if(IncludeResult* r = tryOpen(fs::path(d) / headerName)) { return r; }
                }
                return nullptr;
            }

            void releaseInclude(IncludeResult* result) override {
                if(result) {
                    delete static_cast<std::string*>(result->userData);
                    delete result;
                }
            }

        private:
            IncludeResult* tryOpen(const fs::path& path) {
                std::error_code ec;
                if(!fs::is_regular_file(path, ec)) { return nullptr; }
                auto text = std::make_unique<std::string>();
                if(!readText(path, text.get())) { return nullptr; }
                std::string name = normalPath(path);
                if(record_) {
                    hashBytes(&out_->contentHash, *text);
                    bool known = false;
                    for(const std::string& d : out_->dependencies) { known = known || d == name; }
                    if(!known) { out_->dependencies.push_back(name); }
                }
                std::string* raw = text.release();
                return new IncludeResult(name, raw->data(), raw->size(), raw);
            }

            const std::vector<std::string>& dirs_;
            CompileOutput* out_;
            bool record_;
        };

        bool targetFromBackendName(const std::string& name, yr::ShaderTarget* target) {
            if(name == "vulkan") { *target = yr::ShaderTarget::SPIRV; return true; }
            if(name == "gl") { *target = yr::ShaderTarget::GLSL; return true; }
            if(name == "gles") { *target = yr::ShaderTarget::ESSL; return true; }
            if(name == "d3d11") { *target = yr::ShaderTarget::DXBC; return true; }
            if(name == "d3d12") { *target = yr::ShaderTarget::DXIL; return true; }
            if(name == "webgpu") { *target = yr::ShaderTarget::WGSL; return true; }
            return false;
        }

        /// 전처리 결과에서 "#pragma yr_backends(a, b)" 를 찾습니다. glslang 은 토큰 사이에 공백을 넣어 내보냅니다.
        bool readBackendPragma(const std::string& path, const std::string& preprocessed, CompileOutput* out) {
            std::istringstream lines(preprocessed);
            std::string line;
            while(std::getline(lines, line)) {
                size_t p = line.find("#pragma");
                if(p == std::string::npos) { continue; }
                size_t k = line.find("yr_backends", p);
                if(k == std::string::npos) { continue; }
                size_t open = line.find('(', k);
                size_t close = line.find(')', k);
                if(open == std::string::npos || close == std::string::npos || close < open) {
                    std::fprintf(stderr, "%s: #pragma yr_backends 는 yr_backends(이름, ...) 꼴이어야 합니다.\n", path.c_str());
                    return false;
                }
                uint32_t mask = 0;
                std::string token;
                for(size_t i = open + 1; i <= close; ++i) {
                    char c = line[i];
                    if(c == ',' || c == ')' || c == ' ' || c == '\t') {
                        if(!token.empty()) {
                            yr::ShaderTarget t;
                            if(!targetFromBackendName(token, &t)) {
                                std::fprintf(stderr, "%s: #pragma yr_backends 의 모르는 이름 '%s' (vulkan, gl, gles, d3d11, d3d12, webgpu)\n",
                                             path.c_str(), token.c_str());
                                return false;
                            }
                            mask |= 1u << static_cast<uint32_t>(t);
                            token.clear();
                        }
                    }
                    else { token += c; }
                }
                if(out->hasBackendPragma) {
                    std::fprintf(stderr, "%s: #pragma yr_backends 가 둘 이상입니다.\n", path.c_str());
                    return false;
                }
                out->hasBackendPragma = true;
                out->pragmaTargetMask = mask;
            }
            return true;
        }

        constexpr EShMessages VULKAN_MESSAGES = static_cast<EShMessages>(EShMsgSpvRules | EShMsgVulkanRules);
        const char* const PREAMBLE = "#extension GL_GOOGLE_include_directive : require\n";

        void setupVulkanShader(glslang::TShader* shader, EShLanguage lang, const char* const* text, const int* len,
                               const char* const* name) {
            shader->setStringsWithLengthsAndNames(text, len, name, 1);
            shader->setPreamble(PREAMBLE);
            shader->setEnvInput(glslang::EShSourceGlsl, lang, glslang::EShClientVulkan, 100);
            shader->setEnvClient(glslang::EShClientVulkan, glslang::EShTargetVulkan_1_0);
            shader->setEnvTarget(glslang::EShTargetSpv, glslang::EShTargetSpv_1_0);
            shader->setEntryPoint("main");
        }
    }

    bool stageFromPath(const std::string& path, yr::ShaderStage* stage) {
        std::string ext = fs::path(path).extension().string();
        if(ext == ".vert") { *stage = yr::ShaderStage::VERTEX; return true; }
        if(ext == ".frag") { *stage = yr::ShaderStage::FRAGMENT; return true; }
        if(ext == ".geom") { *stage = yr::ShaderStage::GEOMETRY; return true; }
        if(ext == ".tesc") { *stage = yr::ShaderStage::TESS_CONTROL; return true; }
        if(ext == ".tese") { *stage = yr::ShaderStage::TESS_EVALUATION; return true; }
        if(ext == ".comp") { *stage = yr::ShaderStage::COMPUTE; return true; }
        return false;
    }

    void initializeCompiler() { glslang::InitializeProcess(); }
    void finalizeCompiler() { glslang::FinalizeProcess(); }

    bool compileGlsl(const CompileInput& in, CompileOutput* out) {
        *out = CompileOutput{};
        out->contentHash = FNV64_OFFSET;

        std::string source;
        if(!readText(in.path, &source)) {
            std::fprintf(stderr, "%s: 원본을 읽을 수 없습니다.\n", in.path.c_str());
            return false;
        }
        std::string rootName = normalPath(in.path);
        out->dependencies.push_back(rootName);
        hashBytes(&out->contentHash, source);

        EShLanguage lang = toGlslang(in.stage);
        const char* text = source.c_str();
        int len = static_cast<int>(source.size());
        const char* name = rootName.c_str();

        // 1. 전처리만 해서 #pragma yr_backends 를 읽습니다.
        {
            glslang::TShader pre(lang);
            setupVulkanShader(&pre, lang, &text, &len, &name);
            Includer includer(in.includeDirs, out, false);
            std::string preprocessed;
            if(!pre.preprocess(GetDefaultResources(), 450, ENoProfile, false, false, VULKAN_MESSAGES, &preprocessed, includer)) {
                std::fprintf(stderr, "%s", pre.getInfoLog());
                std::fprintf(stderr, "%s: 전처리 실패\n", in.path.c_str());
                return false;
            }
            if(!readBackendPragma(in.path, preprocessed, out)) { return false; }
        }

        // 2. 컴파일. 이때 include 를 의존성과 해시에 넣습니다.
        glslang::TShader shader(lang);
        setupVulkanShader(&shader, lang, &text, &len, &name);
        Includer includer(in.includeDirs, out, true);
        if(!shader.parse(GetDefaultResources(), 450, false, VULKAN_MESSAGES, includer)) {
            std::fprintf(stderr, "%s", shader.getInfoLog());
            std::fprintf(stderr, "%s: 컴파일 실패\n", in.path.c_str());
            return false;
        }
        glslang::TProgram program;
        program.addShader(&shader);
        if(!program.link(VULKAN_MESSAGES)) {
            std::fprintf(stderr, "%s", program.getInfoLog());
            std::fprintf(stderr, "%s: 링크 실패\n", in.path.c_str());
            return false;
        }
        // 링커 객체(쓰지 않은 전역도 남음)에서 samplerShadow 를 선언한 세트를 모읍니다. SPIR-V 의 OpTypeSampler 에는 비교 여부가 없어,
        // 그 단계에서 쓰지 않으면 Tint 가 일반 sampler·texture_2d<f32> 로 적기 때문입니다(WebGPU 는 세트마다 종류가 하나).
        if(glslang::TIntermAggregate* root = program.getIntermediate(lang)->getTreeRoot()->getAsAggregate()) {
            for(TIntermNode* node : root->getSequence()) {
                glslang::TIntermAggregate* objects = node->getAsAggregate();
                if(!objects || objects->getOp() != glslang::EOpLinkerObjects) { continue; }
                for(TIntermNode* o : objects->getSequence()) {
                    const glslang::TIntermSymbol* sym = o->getAsSymbolNode();
                    if(!sym) { continue; }
                    const glslang::TType& t = sym->getType();
                    if(t.getBasicType() != glslang::EbtSampler || !t.getSampler().isPureSampler() || !t.getSampler().isShadow()) { continue; }
                    const glslang::TQualifier& q = t.getQualifier();
                    if(q.hasSet() && q.layoutSet < 32) { out->comparisonSetMask |= 1u << q.layoutSet; }
                }
            }
        }
        glslang::SpvOptions options;
        options.generateDebugInfo = false;
        options.disableOptimizer = true;
        options.validate = false;
        spv::SpvBuildLogger logger;
        glslang::GlslangToSpv(*program.getIntermediate(lang), out->spirv, &logger, &options);
        std::string messages = logger.getAllMessages();
        if(!messages.empty()) { std::fprintf(stderr, "%s: %s", in.path.c_str(), messages.c_str()); }
        if(out->spirv.empty()) {
            std::fprintf(stderr, "%s: SPIR-V 생성 실패\n", in.path.c_str());
            return false;
        }
        return true;
    }

    bool validateSpirv(const std::vector<uint32_t>& spirv, const std::string& what) {
        spvtools::SpirvTools tools(SPV_ENV_VULKAN_1_0);
        bool clean = true;
        tools.SetMessageConsumer([&](spv_message_level_t level, const char*, const spv_position_t& pos, const char* msg) {
            if(level <= SPV_MSG_WARNING) {
                std::fprintf(stderr, "%s: SPIR-V 검증(단어 %zu): %s\n", what.c_str(), pos.index, msg);
                clean = false;
            }
        });
        bool ok = tools.Validate(spirv);
        return ok && clean;
    }

    bool validateGlGlsl(const std::string& source, yr::ShaderStage stage, const std::string& what) {
        EShLanguage lang = toGlslang(stage);
        glslang::TShader shader(lang);
        const char* text = source.c_str();
        int len = static_cast<int>(source.size());
        const char* name = what.c_str();
        shader.setStringsWithLengthsAndNames(&text, &len, &name, 1);
        shader.setEnvInput(glslang::EShSourceGlsl, lang, glslang::EShClientNone, 0);
        shader.setEntryPoint("main");
        if(!shader.parse(GetDefaultResources(), 100, false, EShMsgDefault)) {
            std::fprintf(stderr, "%s", shader.getInfoLog());
            std::fprintf(stderr, "%s: 만든 GLSL 이 컴파일되지 않습니다.\n", what.c_str());
            return false;
        }
        glslang::TProgram program;
        program.addShader(&shader);
        if(!program.link(EShMsgDefault)) {
            std::fprintf(stderr, "%s", program.getInfoLog());
            std::fprintf(stderr, "%s: 만든 GLSL 이 링크되지 않습니다.\n", what.c_str());
            return false;
        }
        return true;
    }
}
