#include "yr_ui_syntax.h"

#include <cstring>
#include <initializer_list>

namespace yr::ui {

    namespace {
        // 낱말 표(바이트 오름차순 — lexSyntaxLine 이 이분 찾기). GLSL 은 4.60·Vulkan GLSL 의 예약어·꼴·내장 변수·내장 함수 가운데 자주 쓰는 것,
        // JI 는 tools/yr_scripting 의 키워드·기본 꼴(yr_scripting_lsp.cpp KEYWORDS·INT_NAMES, src/script/yr_script_front.cpp BUILTIN_NAMES)과 clone.
        const SyntaxWord GLSL_WORDS[] = {
            { "abs", SyntaxKind::BUILTIN }, { "accelerationStructureEXT", SyntaxKind::TYPE }, { "acos", SyntaxKind::BUILTIN },
            { "acosh", SyntaxKind::BUILTIN }, { "all", SyntaxKind::BUILTIN }, { "any", SyntaxKind::BUILTIN }, { "asin", SyntaxKind::BUILTIN },
            { "asinh", SyntaxKind::BUILTIN }, { "atan", SyntaxKind::BUILTIN }, { "atanh", SyntaxKind::BUILTIN }, { "atomicAdd", SyntaxKind::BUILTIN },
            { "atomicAnd", SyntaxKind::BUILTIN }, { "atomicCompSwap", SyntaxKind::BUILTIN }, { "atomicExchange", SyntaxKind::BUILTIN },
            { "atomicMax", SyntaxKind::BUILTIN }, { "atomicMin", SyntaxKind::BUILTIN }, { "atomicOr", SyntaxKind::BUILTIN },
            { "atomicXor", SyntaxKind::BUILTIN }, { "atomic_uint", SyntaxKind::TYPE }, { "attribute", SyntaxKind::KEYWORD },
            { "barrier", SyntaxKind::BUILTIN }, { "bitCount", SyntaxKind::BUILTIN }, { "bitfieldExtract", SyntaxKind::BUILTIN },
            { "bitfieldInsert", SyntaxKind::BUILTIN }, { "bitfieldReverse", SyntaxKind::BUILTIN }, { "bool", SyntaxKind::TYPE },
            { "break", SyntaxKind::KEYWORD }, { "buffer", SyntaxKind::KEYWORD }, { "bvec2", SyntaxKind::TYPE }, { "bvec3", SyntaxKind::TYPE },
            { "bvec4", SyntaxKind::TYPE }, { "case", SyntaxKind::KEYWORD }, { "ceil", SyntaxKind::BUILTIN }, { "centroid", SyntaxKind::KEYWORD },
            { "clamp", SyntaxKind::BUILTIN }, { "coherent", SyntaxKind::KEYWORD }, { "const", SyntaxKind::KEYWORD },
            { "continue", SyntaxKind::KEYWORD }, { "cos", SyntaxKind::BUILTIN }, { "cosh", SyntaxKind::BUILTIN }, { "cross", SyntaxKind::BUILTIN },
            { "dFdx", SyntaxKind::BUILTIN }, { "dFdy", SyntaxKind::BUILTIN }, { "default", SyntaxKind::KEYWORD }, { "degrees", SyntaxKind::BUILTIN },
            { "determinant", SyntaxKind::BUILTIN }, { "discard", SyntaxKind::KEYWORD }, { "distance", SyntaxKind::BUILTIN },
            { "dmat2", SyntaxKind::TYPE }, { "dmat2x2", SyntaxKind::TYPE }, { "dmat2x3", SyntaxKind::TYPE }, { "dmat2x4", SyntaxKind::TYPE },
            { "dmat3", SyntaxKind::TYPE }, { "dmat3x2", SyntaxKind::TYPE }, { "dmat3x3", SyntaxKind::TYPE }, { "dmat3x4", SyntaxKind::TYPE },
            { "dmat4", SyntaxKind::TYPE }, { "dmat4x2", SyntaxKind::TYPE }, { "dmat4x3", SyntaxKind::TYPE }, { "dmat4x4", SyntaxKind::TYPE },
            { "do", SyntaxKind::KEYWORD }, { "dot", SyntaxKind::BUILTIN }, { "double", SyntaxKind::TYPE }, { "dvec2", SyntaxKind::TYPE },
            { "dvec3", SyntaxKind::TYPE }, { "dvec4", SyntaxKind::TYPE }, { "else", SyntaxKind::KEYWORD }, { "equal", SyntaxKind::BUILTIN },
            { "exp", SyntaxKind::BUILTIN }, { "exp2", SyntaxKind::BUILTIN }, { "faceforward", SyntaxKind::BUILTIN }, { "false", SyntaxKind::KEYWORD },
            { "findLSB", SyntaxKind::BUILTIN }, { "findMSB", SyntaxKind::BUILTIN }, { "flat", SyntaxKind::KEYWORD }, { "float", SyntaxKind::TYPE },
            { "floatBitsToInt", SyntaxKind::BUILTIN }, { "floatBitsToUint", SyntaxKind::BUILTIN }, { "floor", SyntaxKind::BUILTIN },
            { "fma", SyntaxKind::BUILTIN }, { "for", SyntaxKind::KEYWORD }, { "fract", SyntaxKind::BUILTIN }, { "fwidth", SyntaxKind::BUILTIN },
            { "gl_ClipDistance", SyntaxKind::BUILTIN }, { "gl_FragCoord", SyntaxKind::BUILTIN }, { "gl_FragDepth", SyntaxKind::BUILTIN },
            { "gl_FrontFacing", SyntaxKind::BUILTIN }, { "gl_GlobalInvocationID", SyntaxKind::BUILTIN }, { "gl_InstanceID", SyntaxKind::BUILTIN },
            { "gl_InstanceIndex", SyntaxKind::BUILTIN }, { "gl_Layer", SyntaxKind::BUILTIN }, { "gl_LocalInvocationID", SyntaxKind::BUILTIN },
            { "gl_LocalInvocationIndex", SyntaxKind::BUILTIN }, { "gl_NumWorkGroups", SyntaxKind::BUILTIN }, { "gl_PointCoord", SyntaxKind::BUILTIN },
            { "gl_PointSize", SyntaxKind::BUILTIN }, { "gl_Position", SyntaxKind::BUILTIN }, { "gl_PrimitiveID", SyntaxKind::BUILTIN },
            { "gl_SampleID", SyntaxKind::BUILTIN }, { "gl_SampleMask", SyntaxKind::BUILTIN }, { "gl_VertexID", SyntaxKind::BUILTIN },
            { "gl_VertexIndex", SyntaxKind::BUILTIN }, { "gl_ViewportIndex", SyntaxKind::BUILTIN }, { "gl_WorkGroupID", SyntaxKind::BUILTIN },
            { "gl_WorkGroupSize", SyntaxKind::BUILTIN }, { "greaterThan", SyntaxKind::BUILTIN }, { "greaterThanEqual", SyntaxKind::BUILTIN },
            { "groupMemoryBarrier", SyntaxKind::BUILTIN }, { "highp", SyntaxKind::KEYWORD }, { "if", SyntaxKind::KEYWORD },
            { "iimage1D", SyntaxKind::TYPE }, { "iimage2D", SyntaxKind::TYPE }, { "iimage2DArray", SyntaxKind::TYPE },
            { "iimage3D", SyntaxKind::TYPE }, { "iimageBuffer", SyntaxKind::TYPE }, { "iimageCube", SyntaxKind::TYPE },
            { "image1D", SyntaxKind::TYPE }, { "image2D", SyntaxKind::TYPE }, { "image2DArray", SyntaxKind::TYPE }, { "image3D", SyntaxKind::TYPE },
            { "imageAtomicAdd", SyntaxKind::BUILTIN }, { "imageBuffer", SyntaxKind::TYPE }, { "imageCube", SyntaxKind::TYPE },
            { "imageLoad", SyntaxKind::BUILTIN }, { "imageSize", SyntaxKind::BUILTIN }, { "imageStore", SyntaxKind::BUILTIN },
            { "in", SyntaxKind::KEYWORD }, { "inout", SyntaxKind::KEYWORD }, { "int", SyntaxKind::TYPE }, { "intBitsToFloat", SyntaxKind::BUILTIN },
            { "invariant", SyntaxKind::KEYWORD }, { "inverse", SyntaxKind::BUILTIN }, { "inversesqrt", SyntaxKind::BUILTIN },
            { "isampler1D", SyntaxKind::TYPE }, { "isampler2D", SyntaxKind::TYPE }, { "isampler2DArray", SyntaxKind::TYPE },
            { "isampler2DMS", SyntaxKind::TYPE }, { "isampler2DMSArray", SyntaxKind::TYPE }, { "isampler3D", SyntaxKind::TYPE },
            { "isamplerBuffer", SyntaxKind::TYPE }, { "isamplerCube", SyntaxKind::TYPE }, { "isamplerCubeArray", SyntaxKind::TYPE },
            { "isinf", SyntaxKind::BUILTIN }, { "isnan", SyntaxKind::BUILTIN }, { "isubpassInput", SyntaxKind::TYPE },
            { "itexture2D", SyntaxKind::TYPE }, { "itexture2DArray", SyntaxKind::TYPE }, { "itexture3D", SyntaxKind::TYPE },
            { "itextureCube", SyntaxKind::TYPE }, { "ivec2", SyntaxKind::TYPE }, { "ivec3", SyntaxKind::TYPE }, { "ivec4", SyntaxKind::TYPE },
            { "layout", SyntaxKind::KEYWORD }, { "length", SyntaxKind::BUILTIN }, { "lessThan", SyntaxKind::BUILTIN },
            { "lessThanEqual", SyntaxKind::BUILTIN }, { "log", SyntaxKind::BUILTIN }, { "log2", SyntaxKind::BUILTIN },
            { "lowp", SyntaxKind::KEYWORD }, { "mat2", SyntaxKind::TYPE }, { "mat2x2", SyntaxKind::TYPE }, { "mat2x3", SyntaxKind::TYPE },
            { "mat2x4", SyntaxKind::TYPE }, { "mat3", SyntaxKind::TYPE }, { "mat3x2", SyntaxKind::TYPE }, { "mat3x3", SyntaxKind::TYPE },
            { "mat3x4", SyntaxKind::TYPE }, { "mat4", SyntaxKind::TYPE }, { "mat4x2", SyntaxKind::TYPE }, { "mat4x3", SyntaxKind::TYPE },
            { "mat4x4", SyntaxKind::TYPE }, { "matrixCompMult", SyntaxKind::BUILTIN }, { "max", SyntaxKind::BUILTIN },
            { "mediump", SyntaxKind::KEYWORD }, { "memoryBarrier", SyntaxKind::BUILTIN }, { "memoryBarrierShared", SyntaxKind::BUILTIN },
            { "min", SyntaxKind::BUILTIN }, { "mix", SyntaxKind::BUILTIN }, { "mod", SyntaxKind::BUILTIN }, { "modf", SyntaxKind::BUILTIN },
            { "noperspective", SyntaxKind::KEYWORD }, { "normalize", SyntaxKind::BUILTIN }, { "not", SyntaxKind::BUILTIN },
            { "notEqual", SyntaxKind::BUILTIN }, { "out", SyntaxKind::KEYWORD }, { "outerProduct", SyntaxKind::BUILTIN },
            { "packHalf2x16", SyntaxKind::BUILTIN }, { "packSnorm2x16", SyntaxKind::BUILTIN }, { "packSnorm4x8", SyntaxKind::BUILTIN },
            { "packUnorm2x16", SyntaxKind::BUILTIN }, { "packUnorm4x8", SyntaxKind::BUILTIN }, { "patch", SyntaxKind::KEYWORD },
            { "pow", SyntaxKind::BUILTIN }, { "precise", SyntaxKind::KEYWORD }, { "precision", SyntaxKind::KEYWORD },
            { "radians", SyntaxKind::BUILTIN }, { "rayQueryEXT", SyntaxKind::TYPE }, { "readonly", SyntaxKind::KEYWORD },
            { "reflect", SyntaxKind::BUILTIN }, { "refract", SyntaxKind::BUILTIN }, { "restrict", SyntaxKind::KEYWORD },
            { "return", SyntaxKind::KEYWORD }, { "round", SyntaxKind::BUILTIN }, { "roundEven", SyntaxKind::BUILTIN },
            { "sample", SyntaxKind::KEYWORD }, { "sampler", SyntaxKind::TYPE }, { "sampler1D", SyntaxKind::TYPE },
            { "sampler1DShadow", SyntaxKind::TYPE }, { "sampler2D", SyntaxKind::TYPE }, { "sampler2DArray", SyntaxKind::TYPE },
            { "sampler2DArrayShadow", SyntaxKind::TYPE }, { "sampler2DMS", SyntaxKind::TYPE }, { "sampler2DMSArray", SyntaxKind::TYPE },
            { "sampler2DShadow", SyntaxKind::TYPE }, { "sampler3D", SyntaxKind::TYPE }, { "samplerBuffer", SyntaxKind::TYPE },
            { "samplerCube", SyntaxKind::TYPE }, { "samplerCubeArray", SyntaxKind::TYPE }, { "samplerCubeShadow", SyntaxKind::TYPE },
            { "samplerShadow", SyntaxKind::TYPE }, { "shared", SyntaxKind::KEYWORD }, { "sign", SyntaxKind::BUILTIN }, { "sin", SyntaxKind::BUILTIN },
            { "sinh", SyntaxKind::BUILTIN }, { "smooth", SyntaxKind::KEYWORD }, { "smoothstep", SyntaxKind::BUILTIN },
            { "sqrt", SyntaxKind::BUILTIN }, { "step", SyntaxKind::BUILTIN }, { "struct", SyntaxKind::KEYWORD }, { "subpassInput", SyntaxKind::TYPE },
            { "subpassLoad", SyntaxKind::BUILTIN }, { "subroutine", SyntaxKind::KEYWORD }, { "switch", SyntaxKind::KEYWORD },
            { "tan", SyntaxKind::BUILTIN }, { "tanh", SyntaxKind::BUILTIN }, { "texelFetch", SyntaxKind::BUILTIN },
            { "texelFetchOffset", SyntaxKind::BUILTIN }, { "texture", SyntaxKind::BUILTIN }, { "texture2D", SyntaxKind::TYPE },
            { "texture2DArray", SyntaxKind::TYPE }, { "texture3D", SyntaxKind::TYPE }, { "textureCube", SyntaxKind::TYPE },
            { "textureGather", SyntaxKind::BUILTIN }, { "textureGrad", SyntaxKind::BUILTIN }, { "textureLod", SyntaxKind::BUILTIN },
            { "textureOffset", SyntaxKind::BUILTIN }, { "textureProj", SyntaxKind::BUILTIN }, { "textureQueryLevels", SyntaxKind::BUILTIN },
            { "textureSize", SyntaxKind::BUILTIN }, { "transpose", SyntaxKind::BUILTIN }, { "true", SyntaxKind::KEYWORD },
            { "trunc", SyntaxKind::BUILTIN }, { "uimage1D", SyntaxKind::TYPE }, { "uimage2D", SyntaxKind::TYPE },
            { "uimage2DArray", SyntaxKind::TYPE }, { "uimage3D", SyntaxKind::TYPE }, { "uimageBuffer", SyntaxKind::TYPE },
            { "uimageCube", SyntaxKind::TYPE }, { "uint", SyntaxKind::TYPE }, { "uintBitsToFloat", SyntaxKind::BUILTIN },
            { "uniform", SyntaxKind::KEYWORD }, { "unpackHalf2x16", SyntaxKind::BUILTIN }, { "unpackSnorm2x16", SyntaxKind::BUILTIN },
            { "unpackSnorm4x8", SyntaxKind::BUILTIN }, { "unpackUnorm2x16", SyntaxKind::BUILTIN }, { "unpackUnorm4x8", SyntaxKind::BUILTIN },
            { "usampler1D", SyntaxKind::TYPE }, { "usampler2D", SyntaxKind::TYPE }, { "usampler2DArray", SyntaxKind::TYPE },
            { "usampler2DMS", SyntaxKind::TYPE }, { "usampler2DMSArray", SyntaxKind::TYPE }, { "usampler3D", SyntaxKind::TYPE },
            { "usamplerBuffer", SyntaxKind::TYPE }, { "usamplerCube", SyntaxKind::TYPE }, { "usamplerCubeArray", SyntaxKind::TYPE },
            { "usubpassInput", SyntaxKind::TYPE }, { "utexture2D", SyntaxKind::TYPE }, { "utexture2DArray", SyntaxKind::TYPE },
            { "utexture3D", SyntaxKind::TYPE }, { "utextureCube", SyntaxKind::TYPE }, { "uvec2", SyntaxKind::TYPE }, { "uvec3", SyntaxKind::TYPE },
            { "uvec4", SyntaxKind::TYPE }, { "varying", SyntaxKind::KEYWORD }, { "vec2", SyntaxKind::TYPE }, { "vec3", SyntaxKind::TYPE },
            { "vec4", SyntaxKind::TYPE }, { "void", SyntaxKind::TYPE }, { "volatile", SyntaxKind::KEYWORD }, { "while", SyntaxKind::KEYWORD },
            { "writeonly", SyntaxKind::KEYWORD },
        };
        const SyntaxWord JSON_WORDS[] = {
            { "false", SyntaxKind::KEYWORD }, { "null", SyntaxKind::KEYWORD }, { "true", SyntaxKind::KEYWORD },
        };
        const SyntaxWord JI_WORDS[] = {
            { "Entity", SyntaxKind::TYPE }, { "String", SyntaxKind::TYPE }, { "auto", SyntaxKind::KEYWORD }, { "bool", SyntaxKind::TYPE },
            { "break", SyntaxKind::KEYWORD }, { "clone", SyntaxKind::BUILTIN }, { "const", SyntaxKind::KEYWORD }, { "continue", SyntaxKind::KEYWORD },
            { "else", SyntaxKind::KEYWORD }, { "enum", SyntaxKind::KEYWORD }, { "false", SyntaxKind::KEYWORD }, { "float", SyntaxKind::TYPE },
            { "for", SyntaxKind::KEYWORD }, { "if", SyntaxKind::KEYWORD }, { "int16_t", SyntaxKind::TYPE }, { "int32_t", SyntaxKind::TYPE },
            { "int64_t", SyntaxKind::TYPE }, { "int8_t", SyntaxKind::TYPE }, { "namespace", SyntaxKind::KEYWORD }, { "part", SyntaxKind::KEYWORD },
            { "private", SyntaxKind::KEYWORD }, { "public", SyntaxKind::KEYWORD }, { "quat", SyntaxKind::TYPE }, { "return", SyntaxKind::KEYWORD },
            { "struct", SyntaxKind::KEYWORD }, { "true", SyntaxKind::KEYWORD }, { "uint16_t", SyntaxKind::TYPE }, { "uint32_t", SyntaxKind::TYPE },
            { "uint64_t", SyntaxKind::TYPE }, { "uint8_t", SyntaxKind::TYPE }, { "use", SyntaxKind::KEYWORD }, { "using", SyntaxKind::KEYWORD },
            { "vec2", SyntaxKind::TYPE }, { "vec3", SyntaxKind::TYPE }, { "vec4", SyntaxKind::TYPE }, { "void", SyntaxKind::KEYWORD },
            { "while", SyntaxKind::KEYWORD },
        };
    }

    const SyntaxTable SYNTAX_GLSL = { "glsl", GLSL_WORDS, uint32_t(sizeof(GLSL_WORDS) / sizeof(GLSL_WORDS[0])), "//", "/*", "*/", "\"", '\\', '#', 0,
                                      "+-*/%=<>!&|^~?:;,.()[]{}" };
    const SyntaxTable SYNTAX_JSON = { "json", JSON_WORDS, uint32_t(sizeof(JSON_WORDS) / sizeof(JSON_WORDS[0])), nullptr, nullptr, nullptr, "\"", '\\', 0, 0,
                                      ":,[]{}" };
    const SyntaxTable SYNTAX_JI = { "ji", JI_WORDS, uint32_t(sizeof(JI_WORDS) / sizeof(JI_WORDS[0])), "//", "/*", "*/", "\"", '\\', 0, '@',
                                    "+-*/%=<>!&|^~?:;,.()[]{}" };

    const SyntaxTable* findSyntax(StringView name) {
        for (const SyntaxTable* t : { &SYNTAX_GLSL, &SYNTAX_JSON, &SYNTAX_JI }) {
            if (name == StringView(t->name)) { return t; }
        }
        return nullptr;
    }

    uint8_t lexSyntaxLine(const SyntaxTable& table, const char32_t* chars, size_t count, uint8_t state, SyntaxKind* kinds) {
        // chars[i..] 가 ASCII 글 s 로 시작하는가
        auto startsWith = [&](size_t i, const char* s) {
            if (!s || !s[0]) { return false; }
            for (size_t k = 0; s[k]; ++k) {
                if (i + k >= count || chars[i + k] != char32_t(static_cast<unsigned char>(s[k]))) { return false; }
            }
            return true;
        };
        auto isIdentStart = [](char32_t c) { return c == U'_' || ((c | 0x20) >= U'a' && (c | 0x20) <= U'z'); };
        auto isIdent = [](char32_t c) { return c == U'_' || (c >= U'0' && c <= U'9') || ((c | 0x20) >= U'a' && (c | 0x20) <= U'z'); };
        auto isDigit = [](char32_t c) { return c >= U'0' && c <= U'9'; };
        const size_t closeLen = table.blockClose ? std::strlen(table.blockClose) : 0;
        const size_t openLen = table.blockOpen ? std::strlen(table.blockOpen) : 0;
        size_t i = 0;
        // 앞 줄에서 이어진 묶음 주석
        if (state == 1) {
            while (i < count && !startsWith(i, table.blockClose)) { kinds[i++] = SyntaxKind::COMMENT; }
            if (i >= count) { return 1; }
            for (size_t k = 0; k < closeLen; ++k) { kinds[i++] = SyntaxKind::COMMENT; }
        }
        // 전처리 줄: 앞 줄에서 이어졌거나, 첫 공백 아닌 글자가 표의 전처리 글자
        bool pre = state == 2;
        if (!pre && table.preprocessor) {
            size_t k = i;
            while (k < count && (chars[k] == U' ' || chars[k] == U'\t')) { ++k; }
            pre = k < count && chars[k] == char32_t(static_cast<unsigned char>(table.preprocessor));
        }
        while (i < count) {
            const char32_t c = chars[i];
            if (startsWith(i, table.lineComment)) {
                while (i < count) { kinds[i++] = SyntaxKind::COMMENT; }
                return 0;   // 줄 주석 뒤의 '\\' 는 전처리를 잇지 않음
            }
            if (startsWith(i, table.blockOpen)) {
                for (size_t k = 0; k < openLen; ++k) { kinds[i++] = SyntaxKind::COMMENT; }
                while (i < count && !startsWith(i, table.blockClose)) { kinds[i++] = SyntaxKind::COMMENT; }
                if (i >= count) { return 1; }
                for (size_t k = 0; k < closeLen; ++k) { kinds[i++] = SyntaxKind::COMMENT; }
                continue;
            }
            if (table.quotes && c < 0x80 && c != 0 && std::strchr(table.quotes, int(c))) {
                const char32_t q = c;
                kinds[i++] = SyntaxKind::STRING;
                while (i < count) {
                    const char32_t d = chars[i];
                    kinds[i++] = SyntaxKind::STRING;
                    if (table.escape && d == char32_t(static_cast<unsigned char>(table.escape)) && i < count) { kinds[i++] = SyntaxKind::STRING; }
                    else if (d == q) { break; }
                }
                continue;
            }
            if (pre) {
                kinds[i++] = SyntaxKind::PREPROCESSOR;
                continue;
            }
            if (table.tag && c == char32_t(static_cast<unsigned char>(table.tag)) && i + 1 < count && isIdentStart(chars[i + 1])) {
                kinds[i++] = SyntaxKind::PREPROCESSOR;
                while (i < count && isIdent(chars[i])) { kinds[i++] = SyntaxKind::PREPROCESSOR; }
                continue;
            }
            if (isDigit(c) || (c == U'.' && i + 1 < count && isDigit(chars[i + 1]))) {
                // 수: 영숫자·점·밑줄, 지수 뒤 부호(16진이 아닐 때)
                const bool hex = c == U'0' && i + 1 < count && (chars[i + 1] | 0x20) == U'x';
                while (i < count) {
                    const char32_t d = chars[i];
                    const bool sign = (d == U'+' || d == U'-') && !hex && i > 0 && (chars[i - 1] | 0x20) == U'e';
                    if (!isIdent(d) && d != U'.' && !sign) { break; }
                    kinds[i++] = SyntaxKind::NUMBER;
                }
                continue;
            }
            if (isIdentStart(c)) {
                size_t end = i;
                while (end < count && isIdent(chars[end])) { ++end; }
                // 이분 찾기(낱말은 ASCII 라 char32_t 를 그대로 바이트와 견줌)
                SyntaxKind kind = SyntaxKind::TEXT;
                uint32_t lo = 0, hi = table.wordCount;
                while (lo < hi) {
                    const uint32_t mid = (lo + hi) / 2;
                    const char* w = table.words[mid].word;
                    int cmp = 0;
                    size_t k = 0;
                    for (; cmp == 0 && i + k < end && w[k]; ++k) { cmp = int(chars[i + k]) - int(static_cast<unsigned char>(w[k])); }
                    if (cmp == 0) { cmp = i + k < end ? 1 : w[k] ? -1 : 0; }
                    if (cmp == 0) {
                        kind = table.words[mid].kind;
                        break;
                    }
                    if (cmp < 0) { hi = mid; }
                    else { lo = mid + 1; }
                }
                while (i < end) { kinds[i++] = kind; }
                continue;
            }
            kinds[i++] = table.operators && c < 0x80 && c != 0 && std::strchr(table.operators, int(c)) ? SyntaxKind::OPERATOR : SyntaxKind::TEXT;
        }
        // 전처리 줄이 '\\' 로 끝나면 다음 줄로 이어짐
        return pre && count > 0 && chars[count - 1] == U'\\' ? 2 : 0;
    }
}
