#include "yr_shaderc_compile.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include "../../src/core/yr_unique_ptr.h"
#include <sstream>
#include <vector>

#include <glslang/Public/ResourceLimits.h>
#include <glslang/Public/ShaderLang.h>
#include <glslang/MachineIndependent/localintermediate.h>
#include <SPIRV/GlslangToSpv.h>
#include <spirv-tools/libspirv.hpp>
#include <spirv_cross.hpp>

namespace fs = std::filesystem;

namespace yrsc {

    namespace {

        constexpr uint64_t FNV64_OFFSET = 14695981039346656037ull;
        constexpr uint64_t FNV64_PRIME = 1099511628211ull;

        void hashBytes(uint64_t* h, yr::StringView s) {
            for(unsigned char c : s) { *h = (*h ^ c) * FNV64_PRIME; }
        }

        bool readText(const fs::path& path, yr::String* out) {
            std::ifstream f(path, std::ios::binary);
            if(!f) { return false; }
            std::ostringstream ss;
            ss << f.rdbuf();
            const std::string text = ss.str();
            *out = yr::StringView(text.data(), text.size());
            return true;
        }

        yr::String normalPath(const fs::path& p) {
            return fs::absolute(p).lexically_normal().generic_string().c_str();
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
            Includer(const yr::Array<yr::DeepCopyString>& dirs, CompileOutput* out, bool record)
                : dirs_(dirs), out_(out), record_(record) {}

            IncludeResult* includeLocal(const char* headerName, const char* includerName, size_t) override {
                fs::path base = fs::path(includerName).parent_path();
                if(IncludeResult* r = tryOpen(base / headerName)) { return r; }
                return includeSystem(headerName, includerName, 0);
            }

            IncludeResult* includeSystem(const char* headerName, const char*, size_t) override {
                for(const yr::String& d : dirs_) {
                    if(IncludeResult* r = tryOpen(fs::path(d.cStr()) / headerName)) { return r; }
                }
                return nullptr;
            }

            void releaseInclude(IncludeResult* result) override {
                if(result) {
                    delete static_cast<yr::String*>(result->userData);
                    delete result;
                }
            }

        private:
            IncludeResult* tryOpen(const fs::path& path) {
                std::error_code ec;
                if(!fs::is_regular_file(path, ec)) { return nullptr; }
                auto text = yr::makeUnique<yr::String>();
                if(!readText(path, text.get())) { return nullptr; }
                yr::String name = normalPath(path);
                if(record_) {
                    hashBytes(&out_->contentHash, *text);
                    bool known = false;
                    for(const yr::String& d : out_->dependencies) { known = known || d == name; }
                    if(!known) { out_->dependencies.pushBack(name.clone()); }
                }
                yr::String* raw = text.release();
                return new IncludeResult(std::string(name.data(), name.size()), raw->data(), raw->size(), raw);
            }

            const yr::Array<yr::DeepCopyString>& dirs_;
            CompileOutput* out_;
            bool record_;
        };

        bool targetFromBackendName(yr::StringView name, yr::ShaderTarget* target) {
            if(name == "vulkan") { *target = yr::ShaderTarget::SPIRV; return true; }
            if(name == "gl") { *target = yr::ShaderTarget::GLSL; return true; }
            if(name == "gles") { *target = yr::ShaderTarget::ESSL; return true; }
            if(name == "d3d11") { *target = yr::ShaderTarget::DXBC; return true; }
            if(name == "d3d12") { *target = yr::ShaderTarget::DXIL; return true; }
            if(name == "webgpu") { *target = yr::ShaderTarget::WGSL; return true; }
            return false;
        }

        /// 전처리 결과에서 "#pragma yr_backends(a, b)" 를 찾습니다. glslang 은 토큰 사이에 공백을 넣어 내보냅니다.
        bool readBackendPragma(const yr::String& path, yr::StringView preprocessed, CompileOutput* out) {
            std::istringstream lines(std::string(preprocessed.data(), preprocessed.size()));
            std::string rawLine;
            while(std::getline(lines, rawLine)) {
                const yr::String line(rawLine.data(), rawLine.size());
                size_t p = line.find("#pragma");
                if(p == yr::String::NPOS) { continue; }
                // 판 표시(spec-09a Q2): "#pragma yr_ray_query" — 인자 없음. SPIR-V 1.4·DXC *_6_5 로 굽고 대상을 SPIR-V·DXIL 로 좁힙니다.
                size_t q = line.find("yr_ray_query", p);
                if(q != yr::String::NPOS) {
                    bool clean = true;
                    for(size_t i = q + std::strlen("yr_ray_query"); i < line.size(); ++i) {
                        clean = clean && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r');
                    }
                    if(!clean) {
                        std::fprintf(stderr, "%s: #pragma yr_ray_query 는 인자를 받지 않습니다.\n", path.cStr());
                        return false;
                    }
                    if(out->rayQuery) {
                        std::fprintf(stderr, "%s: #pragma yr_ray_query 가 둘 이상입니다.\n", path.cStr());
                        return false;
                    }
                    out->rayQuery = true;
                    continue;
                }
                // 다중 표본 입력 판(spec-04q G9c): "#pragma yr_input_multisample" — 인자 없음. 입력 첨부를 표본마다 읽습니다(사슬 MSAA 전용).
                size_t m = line.find("yr_input_multisample", p);
                if(m != yr::String::NPOS) {
                    bool clean = true;
                    for(size_t i = m + std::strlen("yr_input_multisample"); i < line.size(); ++i) {
                        clean = clean && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r');
                    }
                    if(!clean) {
                        std::fprintf(stderr, "%s: #pragma yr_input_multisample 는 인자를 받지 않습니다.\n", path.cStr());
                        return false;
                    }
                    if(out->inputMultisample) {
                        std::fprintf(stderr, "%s: #pragma yr_input_multisample 가 둘 이상입니다.\n", path.cStr());
                        return false;
                    }
                    out->inputMultisample = true;
                    continue;
                }
                // 자원 표 판(spec-34 IBc): "#pragma yr_texture_table" — 인자 없음. YR_TEXTURE_TABLE 을 펼치고 대상을 SPIR-V·DXIL 로 좁힙니다.
                size_t tt = line.find("yr_texture_table", p);
                if(tt != yr::String::NPOS) {
                    bool clean = true;
                    for(size_t i = tt + std::strlen("yr_texture_table"); i < line.size(); ++i) {
                        clean = clean && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r');
                    }
                    if(!clean) {
                        std::fprintf(stderr, "%s: #pragma yr_texture_table 는 인자를 받지 않습니다.\n", path.cStr());
                        return false;
                    }
                    if(out->textureTable) {
                        std::fprintf(stderr, "%s: #pragma yr_texture_table 가 둘 이상입니다.\n", path.cStr());
                        return false;
                    }
                    out->textureTable = true;
                    continue;
                }
                // 깊이 읽기 자리(spec-09c RT4b): "#pragma yr_depth_load(set, binding)" — 그 샘플 텍스처를 texelFetch 로만 읽는 깊이로 적습니다.
                size_t d = line.find("yr_depth_load", p);
                if(d != yr::String::NPOS) {
                    const size_t open = line.find('(', d), close = line.find(')', d);
                    unsigned long v[2] = { 0, 0 };
                    int got = 0;
                    bool clean = open != yr::String::NPOS && close != yr::String::NPOS && open < close;
                    if(clean) {
                        yr::String token;
                        for(size_t i = open + 1; i <= close && clean; ++i) {
                            const char ch = line[i];
                            if(ch == ',' || ch == ')') {
                                clean = !token.empty() && got < 2 && token.findFirstNotOf("0123456789") == yr::String::NPOS;
                                if(clean) { v[got++] = std::strtoul(token.cStr(), nullptr, 10); }
                                token.clear();
                            }
                            else if(ch != ' ' && ch != '\t') { token += ch; }
                        }
                    }
                    if(!clean || got != 2 || v[0] >= yr::SHADER_SET_COUNT) {
                        std::fprintf(stderr, "%s: #pragma yr_depth_load 는 yr_depth_load(set, binding) 꼴이어야 합니다(세트 0 ~ %u).\n", path.cStr(),
                                     yr::SHADER_SET_COUNT - 1);
                        return false;
                    }
                    for(const auto& e : out->depthLoads) {
                        if(e.first == v[0] && e.second == v[1]) {
                            std::fprintf(stderr, "%s: #pragma yr_depth_load(%lu, %lu) 가 둘 이상입니다(duplicate).\n", path.cStr(), v[0], v[1]);
                            return false;
                        }
                    }
                    out->depthLoads.pushBack({ uint32_t(v[0]), uint32_t(v[1]) });
                    continue;
                }
                size_t k = line.find("yr_backends", p);
                if(k == yr::String::NPOS) { continue; }
                size_t open = line.find('(', k);
                size_t close = line.find(')', k);
                if(open == yr::String::NPOS || close == yr::String::NPOS || close < open) {
                    std::fprintf(stderr, "%s: #pragma yr_backends 는 yr_backends(이름, ...) 꼴이어야 합니다.\n", path.cStr());
                    return false;
                }
                uint32_t mask = 0;
                yr::String token;
                for(size_t i = open + 1; i <= close; ++i) {
                    char c = line[i];
                    if(c == ',' || c == ')' || c == ' ' || c == '\t') {
                        if(!token.empty()) {
                            yr::ShaderTarget t;
                            if(!targetFromBackendName(token, &t)) {
                                std::fprintf(stderr, "%s: #pragma yr_backends 의 모르는 이름 '%s' (vulkan, gl, gles, d3d11, d3d12, webgpu)\n",
                                             path.cStr(), token.cStr());
                                return false;
                            }
                            mask |= 1u << static_cast<uint32_t>(t);
                            token.clear();
                        }
                    }
                    else { token += c; }
                }
                if(out->hasBackendPragma) {
                    std::fprintf(stderr, "%s: #pragma yr_backends 가 둘 이상입니다.\n", path.cStr());
                    return false;
                }
                out->hasBackendPragma = true;
                out->pragmaTargetMask = mask;
            }
            return true;
        }

        constexpr EShMessages VULKAN_MESSAGES = static_cast<EShMessages>(EShMsgSpvRules | EShMsgVulkanRules);
        const char* const PREAMBLE = "#extension GL_GOOGLE_include_directive : require\n";
        /// 전처리 단계: 입력 첨부 매크로를 표식으로만 펼쳐 세트·마스크를 읽습니다.
        const char* const SCAN_PREAMBLE =
            "#extension GL_GOOGLE_include_directive : require\n"
            "#define YR_INPUT_ATTACHMENTS(s, m) yr_input_attachments_decl(s, m)\n"
            "#define YR_INPUT_ATTACHMENT_LOAD(a) yr_input_attachment_load(a)\n"
            "#define YR_INPUT_DEPTH(s) yr_input_depth_decl(s)\n"
            "#define YR_INPUT_DEPTH_LOAD() yr_input_depth_load()\n"
            "#define YR_TEXTURE_TABLE(s, b, name) yr_texture_table_decl(s, b, name)\n";
        /// 자원 표 판(#pragma yr_texture_table)의 컴파일 머리말(spec-34 IBc). 표는 크기 없는 texture2D 배열이고, 번호에 nonuniformEXT 를 붙이는 것은
        /// 쓰는 쪽입니다(도구가 짐작해 붙이지 않음).
        const char* const TABLE_PREAMBLE =
            "#extension GL_EXT_nonuniform_qualifier : require\n"
            "#define YR_TEXTURE_TABLE(s, b, name) layout(set = s, binding = b) uniform texture2D name[]\n";

        /// 정수 상수식 하나(10진·16진, u 접미사, ( ) ~ - * + << >> & ^ |). 전처리 결과의 매크로 인자를 읽는 데만 씁니다.
        class IntExpr {
        public:
            explicit IntExpr(yr::StringView text) : s_(text) {}

            bool parse(int64_t* value) {
                if(!orExpr(value)) { return false; }
                skip();
                return p_ == s_.size();
            }

        private:
            void skip() { while(p_ < s_.size() && (s_[p_] == ' ' || s_[p_] == '\t')) { ++p_; } }
            bool eat(const char* op) {
                skip();
                size_t n = std::strlen(op);
                if(s_.substr(p_, n) != op) { return false; }
                p_ += n;
                return true;
            }
            bool primary(int64_t* v) {
                skip();
                if(eat("(")) { return orExpr(v) && eat(")"); }
                if(eat("~")) { if(!primary(v)) { return false; } *v = ~*v; return true; }
                if(eat("-")) { if(!primary(v)) { return false; } *v = -*v; return true; }
                if(p_ >= s_.size() || !std::isdigit(static_cast<unsigned char>(s_[p_]))) { return false; }
                int base = 10;
                if(s_.substr(p_, 2) == "0x" || s_.substr(p_, 2) == "0X") { base = 16; p_ += 2; }
                int64_t x = 0;
                bool any = false;
                while(p_ < s_.size() && std::isxdigit(static_cast<unsigned char>(s_[p_]))) {
                    char c = s_[p_];
                    int d = std::isdigit(static_cast<unsigned char>(c)) ? c - '0' : (std::tolower(static_cast<unsigned char>(c)) - 'a' + 10);
                    if(d >= base) { return false; }
                    x = x * base + d;
                    any = true;
                    ++p_;
                }
                if(p_ < s_.size() && (s_[p_] == 'u' || s_[p_] == 'U')) { ++p_; }
                *v = x;
                return any;
            }
            bool mul(int64_t* v) {
                if(!primary(v)) { return false; }
                for(int64_t r; eat("*");) { if(!primary(&r)) { return false; } *v *= r; }
                return true;
            }
            bool add(int64_t* v) {
                if(!mul(v)) { return false; }
                for(;;) {
                    int64_t r;
                    if(eat("+")) { if(!mul(&r)) { return false; } *v += r; }
                    else if(eat("-")) { if(!mul(&r)) { return false; } *v -= r; }
                    else { return true; }
                }
            }
            bool shift(int64_t* v) {
                if(!add(v)) { return false; }
                for(;;) {
                    int64_t r;
                    if(eat("<<")) { if(!add(&r) || r < 0 || r > 31) { return false; } *v <<= r; }
                    else if(eat(">>")) { if(!add(&r) || r < 0 || r > 31) { return false; } *v >>= r; }
                    else { return true; }
                }
            }
            bool andExpr(int64_t* v) {
                if(!shift(v)) { return false; }
                for(int64_t r; eat("&");) { if(!shift(&r)) { return false; } *v &= r; }
                return true;
            }
            bool xorExpr(int64_t* v) {
                if(!andExpr(v)) { return false; }
                for(int64_t r; eat("^");) { if(!andExpr(&r)) { return false; } *v ^= r; }
                return true;
            }
            bool orExpr(int64_t* v) {
                if(!xorExpr(v)) { return false; }
                for(int64_t r; eat("|");) { if(!xorExpr(&r)) { return false; } *v |= r; }
                return true;
            }

            yr::StringView s_;
            size_t p_ = 0;
        };

        /// 전처리 결과에서 yr_input_attachments_decl(세트, 마스크) 를 찾아 읽습니다. 없으면 hasInputAttachments 가 거짓으로 남습니다.
        bool readInputAttachments(const yr::String& path, yr::ShaderStage stage, yr::StringView preprocessed, CompileOutput* out) {
            // 깊이 입력(YR_INPUT_DEPTH(set)): 마스크에 SHADER_INPUT_DEPTH_BIT 를 더합니다. 색 입력과 함께 쓰면 세트가 같아야 합니다.
            int64_t depthSet = -1;
            {
                const yr::String dmark = "yr_input_depth_decl";
                const size_t d = preprocessed.find(dmark);
                if(d == yr::String::NPOS) {
                    if(preprocessed.find("yr_input_depth_load") != yr::String::NPOS) {
                        std::fprintf(stderr, "%s: YR_INPUT_DEPTH_LOAD 를 쓰려면 YR_INPUT_DEPTH(set) 로 먼저 선언합니다.\n", path.cStr());
                        return false;
                    }
                }
                else {
                    if(preprocessed.find(dmark, d + dmark.size()) != yr::String::NPOS) {
                        std::fprintf(stderr, "%s: YR_INPUT_DEPTH 가 둘 이상입니다(셰이더마다 하나).\n", path.cStr());
                        return false;
                    }
                    if(stage != yr::ShaderStage::FRAGMENT) {
                        std::fprintf(stderr, "%s: 깊이 입력(YR_INPUT_DEPTH)은 조각 셰이더에서만 씁니다.\n", path.cStr());
                        return false;
                    }
                    const size_t open = preprocessed.find('(', d);
                    const size_t close = open == yr::String::NPOS ? yr::String::NPOS : preprocessed.find(')', open);
                    if(close == yr::String::NPOS || !IntExpr(preprocessed.substr(open + 1, close - open - 1)).parse(&depthSet) ||
                       depthSet < 0 || depthSet >= int64_t(yr::SHADER_SET_COUNT)) {
                        std::fprintf(stderr, "%s: YR_INPUT_DEPTH(set) 의 인자는 0~%u 의 정수 상수식이어야 합니다.\n", path.cStr(), yr::SHADER_SET_COUNT - 1);
                        return false;
                    }
                }
            }
            const yr::String mark = "yr_input_attachments_decl";
            size_t at = preprocessed.find(mark);
            if(at == yr::String::NPOS) {
                if(preprocessed.find("yr_input_attachment_load") != yr::String::NPOS) {
                    std::fprintf(stderr, "%s: YR_INPUT_ATTACHMENT_LOAD 를 쓰려면 YR_INPUT_ATTACHMENTS(set, mask) 로 먼저 선언합니다.\n", path.cStr());
                    return false;
                }
                if(depthSet >= 0) {
                    out->hasInputAttachments = true;
                    out->inputAttachmentSet = static_cast<uint32_t>(depthSet);
                    out->inputAttachmentMask = yr::SHADER_INPUT_DEPTH_BIT;
                }
                return true;
            }
            if(preprocessed.find(mark, at + mark.size()) != yr::String::NPOS) {
                std::fprintf(stderr, "%s: YR_INPUT_ATTACHMENTS 가 둘 이상입니다(셰이더마다 하나).\n", path.cStr());
                return false;
            }
            if(stage != yr::ShaderStage::FRAGMENT) {
                std::fprintf(stderr, "%s: 입력 첨부(YR_INPUT_ATTACHMENTS)는 조각 셰이더에서만 씁니다.\n", path.cStr());
                return false;
            }
            size_t open = preprocessed.find('(', at);
            int depth = 0;
            size_t comma = yr::String::NPOS, close = yr::String::NPOS;
            for(size_t i = open; open != yr::String::NPOS && i < preprocessed.size(); ++i) {
                char c = preprocessed[i];
                if(c == '(') { ++depth; }
                else if(c == ')') { if(--depth == 0) { close = i; break; } }
                else if(c == ',' && depth == 1) {
                    if(comma != yr::String::NPOS) { comma = yr::String::NPOS; break; }
                    comma = i;
                }
            }
            int64_t set = -1, mask = -1;
            bool ok = comma != yr::String::NPOS && close != yr::String::NPOS &&
                      IntExpr(preprocessed.substr(open + 1, comma - open - 1)).parse(&set) &&
                      IntExpr(preprocessed.substr(comma + 1, close - comma - 1)).parse(&mask);
            if(!ok) {
                std::fprintf(stderr, "%s: YR_INPUT_ATTACHMENTS(set, mask) 의 두 인자는 정수 상수식이어야 합니다.\n", path.cStr());
                return false;
            }
            if(set < 0 || set >= int64_t(yr::SHADER_SET_COUNT) || mask <= 0 || mask >= (int64_t(1) << yr::SHADER_INPUT_ATTACHMENT_MAX)) {
                std::fprintf(stderr, "%s: YR_INPUT_ATTACHMENTS(%lld, %lld) — 세트는 0~%u, 마스크는 1~%u 이어야 합니다.\n", path.cStr(),
                             static_cast<long long>(set), static_cast<long long>(mask), yr::SHADER_SET_COUNT - 1,
                             (1u << yr::SHADER_INPUT_ATTACHMENT_MAX) - 1);
                return false;
            }
            if(depthSet >= 0 && depthSet != set) {
                std::fprintf(stderr, "%s: YR_INPUT_DEPTH(%lld) 와 YR_INPUT_ATTACHMENTS(%lld, ...) 의 세트가 다릅니다(같은 배열의 마지막 칸).\n", path.cStr(),
                             static_cast<long long>(depthSet), static_cast<long long>(set));
                return false;
            }
            out->hasInputAttachments = true;
            out->inputAttachmentSet = static_cast<uint32_t>(set);
            out->inputAttachmentMask = static_cast<uint32_t>(mask) | (depthSet >= 0 ? yr::SHADER_INPUT_DEPTH_BIT : 0u);
            return true;
        }

        /// 컴파일 단계의 입력 첨부 매크로. 배열 칸 j 는 마스크의 j 번째 비트이고, 마스크에 없는 번호를 읽으면 YR_IA_LOAD_<a> 가
        /// 선언되지 않은 이름으로 남아 컴파일 오류가 납니다. 번호는 정수 글자(또는 그렇게 펼쳐지는 매크로)여야 합니다.
        /// ms 면 다중 표본 판(spec-04q G9c, #pragma yr_input_multisample): Vulkan subpassInputMS·subpassLoad(x, gl_SampleID), 텍스처 판
        /// texture2DMS·texelFetch(x, p, gl_SampleID), fetch 판은 같은 출력 변수(표본마다 돌게 gl_SampleID 를 읽음).
        yr::String inputPreamble(InputVariant variant, uint32_t mask, bool ms) {
            yr::String p = PREAMBLE;
            if(mask == 0) { return p; }
            uint32_t count = 0;
            for(uint32_t a = 0; a <= yr::SHADER_INPUT_ATTACHMENT_MAX; ++a) { count += (mask >> a) & 1u; }   // 깊이 비트(마지막 칸)까지
            const bool colors = (mask & (yr::SHADER_INPUT_DEPTH_BIT - 1u)) != 0;
            const bool depth = (mask & yr::SHADER_INPUT_DEPTH_BIT) != 0;
            // 하나면 배열이 아닌 변수로 둡니다(Tint 가 길이 1 인 핸들 배열을 읽지 못함 — 레이아웃의 개수는 1 로 같음).
            const yr::String n = count == 1 ? yr::String() : "[" + yr::String::number(count) + "]";
            // 선언은 배열 하나이고 색 입력이 있으면 YR_INPUT_ATTACHMENTS 가, 깊이만이면 YR_INPUT_DEPTH 가 냅니다(다른 쪽은 빈 매크로).
            yr::String decl;
            if(variant == InputVariant::VULKAN) {
                decl = yr::String("layout(input_attachment_index = 0, set = s, binding = 0) uniform ") + (ms ? "subpassInputMS" : "subpassInput")
                    + " yr_input_attachments" + n + ";";
            }
            else if(variant == InputVariant::TEXTURE) {
                p += "#extension GL_EXT_samplerless_texture_functions : require\n";
                decl = yr::String("layout(set = s, binding = 0) uniform ") + (ms ? "texture2DMS" : "texture2D") + " yr_input_attachments" + n + ";";
            }
            else if(variant == InputVariant::FETCH) {
                for(uint32_t a = 0; a < yr::SHADER_INPUT_ATTACHMENT_MAX; ++a) {
                    if(!((mask >> a) & 1u)) { continue; }
                    decl += " layout(location = " + yr::String::number(a) + ") out vec4 yr_input_attachment_" + yr::String::number(a) + ";";
                }
                // 깊이: 자리표시 출력(location 7 — 색 첨부 상한 밖). ESSL_FETCH 를 만들 때 선언을 지우고 gl_LastFragDepthARM 으로 바꿉니다
                // (yr_shaderc_targets.cpp, GL_ARM_shader_framebuffer_fetch_depth_stencil).
                if(depth) { decl += " layout(location = 7) out vec4 yr_input_depth_fetch;"; }
            }
            p += "#define YR_INPUT_ATTACHMENTS(s, m) " + (colors ? decl.view() : yr::StringView()) + "\n";
            p += "#define YR_INPUT_DEPTH(s) " + (colors ? yr::StringView() : decl.view()) + "\n";
            p += "#define YR_IA_LOAD_CAT(a) YR_IA_LOAD_##a\n";
            p += "#define YR_INPUT_ATTACHMENT_LOAD(a) YR_IA_LOAD_CAT(a)\n";
            uint32_t j = 0;
            for(uint32_t a = 0; a < yr::SHADER_INPUT_ATTACHMENT_MAX; ++a) {
                if(!((mask >> a) & 1u)) { continue; }
                const yr::String slot = count == 1 ? yr::String("yr_input_attachments") : "yr_input_attachments[" + yr::String::number(j++) + "]";
                p += "#define YR_IA_LOAD_" + yr::String::number(a) + " ";
                if(variant == InputVariant::VULKAN) { p += "subpassLoad(" + slot + (ms ? ", gl_SampleID)\n" : ")\n"); }
                else if(variant == InputVariant::TEXTURE) { p += "texelFetch(" + slot + ", ivec2(gl_FragCoord.xy), " + (ms ? "gl_SampleID)\n" : "0)\n"); }
                else if(variant == InputVariant::FETCH) {
                    // 다중 표본이면 gl_SampleID 를 읽어 표본마다 돌게 함(읽은 값은 0 을 곱해 버림 — fetch 가 그 표본의 값을 줌)
                    if(ms) { p += "(yr_input_attachment_" + yr::String::number(a) + " + vec4(0.0 * float(gl_SampleID)))\n"; }
                    else { p += "yr_input_attachment_" + yr::String::number(a) + "\n"; }
                }
            }
            if(depth) {
                const yr::String slot = count == 1 ? yr::String("yr_input_attachments") : "yr_input_attachments[" + yr::String::number(count - 1) + "]";
                p += "#define YR_INPUT_DEPTH_LOAD() ";
                if(variant == InputVariant::VULKAN) { p += "subpassLoad(" + slot + (ms ? ", gl_SampleID).r\n" : ").r\n"); }
                else if(variant == InputVariant::TEXTURE) { p += "texelFetch(" + slot + ", ivec2(gl_FragCoord.xy), " + (ms ? "gl_SampleID).r\n" : "0).r\n"); }
                else { p += "yr_input_depth_fetch.x\n"; }
            }
            return p;
        }

        /// rayQuery 면 Vulkan 1.2·SPIR-V 1.4(#pragma yr_ray_query), 아니면 Vulkan 1.0·SPIR-V 1.0 입니다.
        void setupVulkanShader(glslang::TShader* shader, EShLanguage lang, const char* const* text, const int* len,
                               const char* const* name, const yr::String& preamble, bool rayQuery) {
            shader->setStringsWithLengthsAndNames(text, len, name, 1);
            shader->setPreamble(preamble.cStr());
            shader->setEnvInput(glslang::EShSourceGlsl, lang, glslang::EShClientVulkan, 100);
            shader->setEnvClient(glslang::EShClientVulkan, rayQuery ? glslang::EShTargetVulkan_1_2 : glslang::EShTargetVulkan_1_0);
            shader->setEnvTarget(glslang::EShTargetSpv, rayQuery ? glslang::EShTargetSpv_1_4 : glslang::EShTargetSpv_1_0);
            shader->setEntryPoint("main");
        }
    }

    bool stageFromPath(const yr::String& path, yr::ShaderStage* stage) {
        const yr::String ext = fs::path(path.cStr()).extension().string().c_str();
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

        yr::String source;
        if(!readText(in.path.cStr(), &source)) {
            std::fprintf(stderr, "%s: 원본을 읽을 수 없습니다.\n", in.path.cStr());
            return false;
        }
        yr::String rootName = normalPath(in.path.cStr());
        out->dependencies.pushBack(rootName.clone());
        hashBytes(&out->contentHash, source);

        EShLanguage lang = toGlslang(in.stage);
        const char* text = source.cStr();
        int len = static_cast<int>(source.size());
        const char* name = rootName.cStr();

        // 1. 전처리만 해서 #pragma yr_backends 와 입력 첨부(세트·마스크)를 읽습니다.
        const yr::String scanPreamble = SCAN_PREAMBLE;
        {
            glslang::TShader pre(lang);
            setupVulkanShader(&pre, lang, &text, &len, &name, scanPreamble, false);
            Includer includer(in.includeDirs, out, false);
            std::string preprocessed;
            if(!pre.preprocess(GetDefaultResources(), 450, ENoProfile, false, false, VULKAN_MESSAGES, &preprocessed, includer)) {
                std::fprintf(stderr, "%s", pre.getInfoLog());
                std::fprintf(stderr, "%s: 전처리 실패\n", in.path.cStr());
                return false;
            }
            if(!readBackendPragma(in.path, yr::StringView(preprocessed.data(), preprocessed.size()), out)) { return false; }
            if(!readInputAttachments(in.path, in.stage, yr::StringView(preprocessed.data(), preprocessed.size()), out)) { return false; }
            // 자원 표(spec-34 IBc): 표시 없이 YR_TEXTURE_TABLE 을 쓰면 도구 오류, 표시만 있고 표가 없어도 오류(판 표시가 대상을 좁히므로).
            const bool tableDecl = preprocessed.find("yr_texture_table_decl") != std::string::npos;
            if(tableDecl && !out->textureTable) {
                std::fprintf(stderr, "%s: YR_TEXTURE_TABLE(자원 표)을 쓰려면 #pragma yr_texture_table 를 적으십시오(SPIR-V·DXIL 만 굽고 "
                             "GL·GLES·WebGPU·D3D11 은 굽지 않음 — 그 백엔드는 세트 판 셰이더를 따로 둡니다) (no pragma).\n", in.path.cStr());
                return false;
            }
            if(!tableDecl && out->textureTable) {
                std::fprintf(stderr, "%s: #pragma yr_texture_table 가 있지만 YR_TEXTURE_TABLE 선언이 없습니다(표를 쓰지 않는 단계에는 표시를 두지 마십시오) (no table).\n",
                             in.path.cStr());
                return false;
            }
        }

        // 2. 컴파일. 이때 include 를 의존성과 해시에 넣습니다. 입력 첨부는 in.variant 의 꼴로 펼칩니다.
        if(out->inputMultisample && out->inputAttachmentMask == 0) {
            std::fprintf(stderr, "%s: #pragma yr_input_multisample 는 입력 첨부(YR_INPUT_ATTACHMENTS·YR_INPUT_DEPTH)를 쓰는 조각 셰이더만 씁니다.\n", in.path.cStr());
            return false;
        }
        yr::String preamble = inputPreamble(in.variant, out->inputAttachmentMask, out->inputMultisample);
        if(out->textureTable) { preamble += TABLE_PREAMBLE; }
        glslang::TShader shader(lang);
        setupVulkanShader(&shader, lang, &text, &len, &name, preamble, out->rayQuery);
        Includer includer(in.includeDirs, out, true);
        if(!shader.parse(GetDefaultResources(), 450, false, VULKAN_MESSAGES, includer)) {
            std::fprintf(stderr, "%s", shader.getInfoLog());
            std::fprintf(stderr, "%s: 컴파일 실패\n", in.path.cStr());
            return false;
        }
        glslang::TProgram program;
        program.addShader(&shader);
        if(!program.link(VULKAN_MESSAGES)) {
            std::fprintf(stderr, "%s", program.getInfoLog());
            std::fprintf(stderr, "%s: 링크 실패\n", in.path.cStr());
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
        std::vector<unsigned int> spirv;
        glslang::GlslangToSpv(*program.getIntermediate(lang), spirv, &logger, &options);
        out->spirv.assign(spirv.data(), spirv.size());
        const std::string messages = logger.getAllMessages();
        if(!messages.empty()) { std::fprintf(stderr, "%s: %s", in.path.cStr(), messages.c_str()); }
        if(out->spirv.empty()) {
            std::fprintf(stderr, "%s: SPIR-V 생성 실패\n", in.path.cStr());
            return false;
        }
        // 판 표시 없이 광선 능력을 쓰면 여기서 멈춥니다(spec-09a RT0 결정 2: SPIRV-Cross 가 셰이더 모델을 검사하지 않고 도구 안의 실패는
        // abort 라, 그 앞에서 거름). 도구가 판을 알아서 올리지 않습니다.
        // 같은 훑기에서 구조체 통째 대입도 거릅니다: SPIR-V 1.4 의 glslang 은 지역 구조체를 저장 버퍼 원소에 대입하면
        // OpCopyLogical → OpStore 를 내는데, Adreno 740 드라이버가 이 꼴을 컴파일하지 못합니다(2026-11-13 S23, 파이프라인 생성 실패).
        // 타입 선언이 함수 몸통보다, OpCopyLogical 이 그 값을 쓰는 OpStore 보다 앞에 오므로 한 번 훑으면 됩니다. 읽는 쪽(버퍼 → 지역)은 됨.
        const yr::Array<uint32_t>& w = out->spirv;
        constexpr uint8_t BUFFER_POINTER_TYPE = 1, BUFFER_POINTER = 2, COPY_LOGICAL = 4;
        yr::Array<uint8_t> idKind(w.size() > 3 ? w[3] : 0, 0);   // 헤더 단어 3 = id 상한
        auto kindOf = [&idKind](uint32_t id) -> uint8_t { return id < idKind.size() ? idKind[id] : 0; };
        auto mark = [&idKind](uint32_t id, uint8_t k) { if(id < idKind.size()) { idKind[id] |= k; } };
        for(size_t i = 5; i < w.size();) {
            const uint32_t op = w[i] & 0xFFFFu, n = w[i] >> 16;
            if(n == 0 || i + n > w.size()) { break; }
            constexpr uint32_t OP_TYPE_POINTER = 32, OP_VARIABLE = 59, OP_STORE = 62, OP_ACCESS_CHAIN = 65, OP_IN_BOUNDS_ACCESS_CHAIN = 66,
                OP_PTR_ACCESS_CHAIN = 67, OP_IN_BOUNDS_PTR_ACCESS_CHAIN = 70, OP_COPY_LOGICAL = 400;
            constexpr uint32_t SC_STORAGE_BUFFER = 12, SC_PHYSICAL_STORAGE_BUFFER = 5349;
            if(op == OP_TYPE_POINTER && n == 4 && (w[i + 2] == SC_STORAGE_BUFFER || w[i + 2] == SC_PHYSICAL_STORAGE_BUFFER)) {
                mark(w[i + 1], BUFFER_POINTER_TYPE);
            }
            if((op == OP_VARIABLE || op == OP_ACCESS_CHAIN || op == OP_IN_BOUNDS_ACCESS_CHAIN || op == OP_PTR_ACCESS_CHAIN
                || op == OP_IN_BOUNDS_PTR_ACCESS_CHAIN) && n >= 3 && (kindOf(w[i + 1]) & BUFFER_POINTER_TYPE)) {
                mark(w[i + 2], BUFFER_POINTER);
            }
            if(op == OP_COPY_LOGICAL && n == 4) { mark(w[i + 2], COPY_LOGICAL); }
            if(op == OP_STORE && n >= 3 && (kindOf(w[i + 1]) & BUFFER_POINTER) && (kindOf(w[i + 2]) & COPY_LOGICAL)) {
                std::fprintf(stderr, "%s: 구조체를 저장 버퍼 원소에 통째로 대입했습니다(SPIR-V 1.4 OpCopyLogical → OpStore). "
                             "Adreno 드라이버가 이 꼴을 컴파일하지 못하니 필드별로 쓰십시오.\n", in.path.cStr());
                return false;
            }
            constexpr uint32_t OP_CAPABILITY = 17, CAP_RAY_QUERY_KHR = 4472, CAP_RAY_TRACING_KHR = 4479;
            if(op == OP_CAPABILITY && n == 2) {
                if(w[i + 1] == CAP_RAY_TRACING_KHR) {
                    std::fprintf(stderr, "%s: 레이 파이프라인 단계(GL_EXT_ray_tracing)는 아직 굽지 않습니다(ray query 만).\n", in.path.cStr());
                    return false;
                }
                if(w[i + 1] == CAP_RAY_QUERY_KHR && !out->rayQuery) {
                    std::fprintf(stderr, "%s: ray query(GL_EXT_ray_query)를 쓰려면 #pragma yr_ray_query 를 적으십시오(SPIR-V 1.4·DXC SM 6.5 로 굽고 "
                                 "GL·GLES·WebGPU·D3D11 은 굽지 않음).\n", in.path.cStr());
                    return false;
                }
            }
            i += n;
        }
        return true;
    }

    bool fixInputAttachmentBinding(const yr::String& path, yr::Array<uint32_t>* spirv) {
        yr::Array<uint32_t>& w = *spirv;
        // 이름으로 배열 변수를 찾습니다(OpName, 이름은 NUL 로 끝나는 단어열).
        uint32_t target = 0;
        for(size_t i = 5; i < w.size();) {
            const uint32_t op = w[i] & 0xFFFFu, n = w[i] >> 16;
            if(n == 0 || i + n > w.size()) { break; }
            if(op == 5 && n >= 3 && std::strcmp(reinterpret_cast<const char*>(&w[i + 2]), "yr_input_attachments") == 0) { target = w[i + 1]; }
            i += n;
        }
        if(!target) { return true; }
        // 같은 세트의 정적 UBO·동적 UBO(블록 이름 접두사 yr_dyn_)·결합 샘플러가 있는지를 반영으로 봅니다.
        spirv_cross::Compiler comp(w.data(), w.size());
        const uint32_t set = comp.get_decoration(target, spv::DecorationDescriptorSet);
        spirv_cross::ShaderResources res = comp.get_shader_resources();
        bool hasStatic = false, hasDynamic = false, hasCombined = false;
        for(const spirv_cross::Resource& r : res.uniform_buffers) {
            if(comp.get_decoration(r.id, spv::DecorationDescriptorSet) != set) { continue; }
            (comp.get_name(r.base_type_id).rfind("yr_dyn_", 0) == 0 ? hasDynamic : hasStatic) = true;
        }
        for(const spirv_cross::Resource& r : res.sampled_images) {
            if(comp.get_decoration(r.id, spv::DecorationDescriptorSet) == set) { hasCombined = true; }
        }
        const uint32_t binding = uint32_t(hasStatic) + uint32_t(hasDynamic) + uint32_t(hasCombined);
        bool patched = false;
        for(size_t i = 5; i < w.size();) {
            const uint32_t op = w[i] & 0xFFFFu, n = w[i] >> 16;
            if(op == 71 && n == 4 && w[i + 1] == target && w[i + 2] == uint32_t(spv::DecorationBinding)) {
                w[i + 3] = binding;
                patched = true;
            }
            i += n;
        }
        if(!patched) {
            std::fprintf(stderr, "%s: 입력 첨부 배열에 Binding 장식이 없습니다(도구 버그).\n", path.cStr());
            return false;
        }
        return true;
    }

    bool validateSpirv(const yr::Array<uint32_t>& spirv, const yr::String& what, bool rayQuery) {
        spvtools::SpirvTools tools(rayQuery ? SPV_ENV_VULKAN_1_2 : SPV_ENV_VULKAN_1_0);
        bool clean = true;
        tools.SetMessageConsumer([&](spv_message_level_t level, const char*, const spv_position_t& pos, const char* msg) {
            if(level <= SPV_MSG_WARNING) {
                std::fprintf(stderr, "%s: SPIR-V 검증(단어 %zu): %s\n", what.cStr(), pos.index, msg);
                clean = false;
            }
        });
        bool ok = tools.Validate(spirv.data(), spirv.size());
        return ok && clean;
    }

    bool validateGlGlsl(yr::StringView source, yr::ShaderStage stage, const yr::String& what) {
        EShLanguage lang = toGlslang(stage);
        glslang::TShader shader(lang);
        const char* text = source.data();
        int len = static_cast<int>(source.size());
        const char* name = what.cStr();
        shader.setStringsWithLengthsAndNames(&text, &len, &name, 1);
        shader.setEnvInput(glslang::EShSourceGlsl, lang, glslang::EShClientNone, 0);
        shader.setEntryPoint("main");
        if(!shader.parse(GetDefaultResources(), 100, false, EShMsgDefault)) {
            std::fprintf(stderr, "%s", shader.getInfoLog());
            std::fprintf(stderr, "%s: 만든 GLSL 이 컴파일되지 않습니다.\n", what.cStr());
            return false;
        }
        glslang::TProgram program;
        program.addShader(&shader);
        if(!program.link(EShMsgDefault)) {
            std::fprintf(stderr, "%s", program.getInfoLog());
            std::fprintf(stderr, "%s: 만든 GLSL 이 링크되지 않습니다.\n", what.cStr());
            return false;
        }
        return true;
    }
}
