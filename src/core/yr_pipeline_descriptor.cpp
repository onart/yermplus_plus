#include "yr_pipeline_descriptor.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

namespace yr {

    PipelineDescriptor::Result PipelineDescriptor::parse(const char* text, size_t size, PipelineDescriptor* out, uint32_t* lineOut) {
        static const char* const SEMANTICS[VERTEX_SEMANTIC_COUNT] = { "POSITION", "NORMAL", "TANGENT", "TEXCOORD0", "TEXCOORD1", "COLOR0", "JOINTS0", "WEIGHTS0" };
        struct TypeName { const char* name; VertexType type; uint32_t scalar; };
        static const TypeName TYPES[7] = {
            { "F32", VertexType::F32, 4 }, { "I8", VertexType::I8, 1 }, { "I16", VertexType::I16, 2 }, { "I32", VertexType::I32, 4 },
            { "U8", VertexType::U8, 1 }, { "U16", VertexType::U16, 2 }, { "U32", VertexType::U32, 4 },
        };

        PipelineDescriptor d;
        bool hasName = false, hasVertex = false, hasDoubleSided = false;
        uint32_t stride = 0;
        uint32_t lineNo = 0;
        size_t at = 0;
        if (size >= 3 && std::memcmp(text, "\xEF\xBB\xBF", 3) == 0) { at = 3; }
        auto fail = [&](Result r) {
            if (lineOut) { *lineOut = lineNo; }
            return r;
        };
        while (at < size) {
            ++lineNo;
            size_t end = at;
            while (end < size && text[end] != '\n') { ++end; }
            const size_t next = end + 1;
            if (end > at && text[end - 1] == '\r') { --end; }
            // 줄 [at, end)
            size_t b = at;
            while (b < end && (text[b] == ' ' || text[b] == '\t')) { ++b; }
            if (b == end || text[b] == '#') { at = next; continue; }
            size_t eq = b;
            while (eq < end && text[eq] != '=') { ++eq; }
            if (eq == end) { return fail(Result::SYNTAX); }
            size_t ke = eq;
            while (ke > b && (text[ke - 1] == ' ' || text[ke - 1] == '\t')) { --ke; }
            const std::string key(text + b, ke - b);
            // 값 칸들(공백·탭으로 나눔)
            std::vector<std::string> f;
            for (size_t i = eq + 1; i < end;) {
                while (i < end && (text[i] == ' ' || text[i] == '\t')) { ++i; }
                size_t j = i;
                while (j < end && text[j] != ' ' && text[j] != '\t') { ++j; }
                if (j > i) { f.emplace_back(text + i, j - i); }
                i = j;
            }

            if (key == "name") {
                if (hasName) { return fail(Result::DUPLICATE); }
                if (f.size() != 1) { return fail(Result::SYNTAX); }
                d.name_ = f[0];
                hasName = true;
            }
            else if (key == "vertex") {
                if (hasVertex) { return fail(Result::DUPLICATE); }
                if (f.empty()) { return fail(Result::SYNTAX); }
                for (const std::string& e : f) {
                    const size_t c = e.find(':'), x = e.rfind('x');
                    if (c == std::string::npos || x == std::string::npos || x < c) { return fail(Result::SYNTAX); }
                    const std::string sem = e.substr(0, c), n = e.substr(x + 1);
                    std::string fmt = e.substr(c + 1, x - c - 1);
                    uint32_t s = VERTEX_SEMANTIC_COUNT;
                    for (uint32_t k = 0; k < VERTEX_SEMANTIC_COUNT; ++k) {
                        if (sem == SEMANTICS[k]) { s = k; }
                    }
                    if (s == VERTEX_SEMANTIC_COUNT) { return fail(Result::UNKNOWN_KEY); }
                    bool normalized = false;
                    if (!fmt.empty() && fmt.back() == 'N') { normalized = true; fmt.pop_back(); }
                    const TypeName* t = nullptr;
                    for (const TypeName& tn : TYPES) {
                        if (fmt == tn.name) { t = &tn; }
                    }
                    if (!t) { return fail(Result::UNKNOWN_KEY); }
                    if (normalized && t->scalar == 4) { return fail(Result::BAD_VALUE); }   // N 은 8·16 비트 정수에만
                    if (n.size() != 1 || n[0] < '1' || n[0] > '4') { return fail(Result::BAD_VALUE); }
                    const uint32_t components = uint32_t(n[0] - '0');
                    if (d.layout_.find(VertexSemantic(s))) { return fail(Result::DUPLICATE); }
                    d.layout_.add(VertexSemantic(s), t->type, components, normalized, stride);   // 칸 ≤ 8 은 의미 겹침 검사가 보장
                    stride += (t->scalar * components + 3) / 4 * 4;
                }
                hasVertex = true;
            }
            else if (key == "value") {
                if (f.size() < 2) { return fail(Result::SYNTAX); }
                Value v;
                v.key = f[0];
                const std::string& t = f[1];
                size_t want = 1;
                if (t == "float") { v.type = MaterialValueType::FLOAT; }
                else if (t == "vec2") { v.type = MaterialValueType::VEC2; want = 2; }
                else if (t == "vec3") { v.type = MaterialValueType::VEC3; want = 3; }
                else if (t == "vec4") { v.type = MaterialValueType::VEC4; want = 4; }
                else if (t == "int") { v.type = MaterialValueType::INT; }
                else if (t == "bool") { v.type = MaterialValueType::BOOL; }
                else if (t == "string") { v.type = MaterialValueType::STRING; }
                else { return fail(Result::UNKNOWN_KEY); }
                if (f.size() != 2 + want) { return fail(Result::SYNTAX); }
                if (v.type == MaterialValueType::STRING) { v.text = f[2]; }
                else if (v.type == MaterialValueType::BOOL) {
                    if (f[2] == "0" || f[2] == "false") { v.integer = 0; }
                    else if (f[2] == "1" || f[2] == "true") { v.integer = 1; }
                    else { return fail(Result::BAD_VALUE); }
                }
                else if (v.type == MaterialValueType::INT) {
                    char* e = nullptr;
                    const long n = std::strtol(f[2].c_str(), &e, 10);
                    if (!e || *e || n < INT32_MIN || n > INT32_MAX) { return fail(Result::BAD_VALUE); }
                    v.integer = int32_t(n);
                }
                else {
                    for (size_t k = 0; k < want; ++k) {
                        char* e = nullptr;
                        const float x = std::strtof(f[2 + k].c_str(), &e);
                        if (!e || *e || !std::isfinite(x)) { return fail(Result::BAD_VALUE); }
                        v.number[k] = x;
                    }
                }
                for (const Value& o : d.values_) {
                    if (o.key == v.key) { return fail(Result::DUPLICATE); }
                }
                d.values_.push_back(std::move(v));
            }
            else if (key == "texture") {
                if (f.size() != 3) { return fail(Result::SYNTAX); }
                TextureUse u;
                u.key = f[0];
                if (f[1] == "srgb") { u.srgb = true; }
                else if (f[1] != "linear") { return fail(Result::UNKNOWN_KEY); }
                for (char ch : f[2]) {
                    if (ch == 'r') { u.channels |= CHANNEL_R; }
                    else if (ch == 'g') { u.channels |= CHANNEL_G; }
                    else if (ch == 'b') { u.channels |= CHANNEL_B; }
                    else if (ch == 'a') { u.channels |= CHANNEL_A; }
                    else { return fail(Result::BAD_VALUE); }
                }
                for (const TextureUse& o : d.textures_) {
                    if (o.key == u.key) { return fail(Result::DUPLICATE); }
                }
                d.textures_.push_back(std::move(u));
            }
            else if (key == "alpha") {
                if (f.empty()) { return fail(Result::SYNTAX); }
                for (const std::string& m : f) {
                    if (m == "OPAQUE") { d.alpha_ |= ALPHA_OPAQUE; }
                    else if (m == "MASK") { d.alpha_ |= ALPHA_MASK; }
                    else if (m == "BLEND") { d.alpha_ |= ALPHA_BLEND; }
                    else { return fail(Result::UNKNOWN_KEY); }
                }
            }
            else if (key == "doubleSided") {
                if (hasDoubleSided) { return fail(Result::DUPLICATE); }
                if (f.size() != 1) { return fail(Result::SYNTAX); }
                if (f[0] == "yes") { d.doubleSided_ = true; }
                else if (f[0] != "no") { return fail(Result::BAD_VALUE); }
                hasDoubleSided = true;
            }
            else { return fail(Result::UNKNOWN_KEY); }
            at = next;
        }
        lineNo = 0;
        if (!hasVertex || !d.layout_.find(VertexSemantic::POSITION)) { return fail(Result::MISSING); }
        d.layout_.stride = uint16_t(stride);
        *out = std::move(d);
        if (lineOut) { *lineOut = 0; }
        return Result::OK;
    }

    const PipelineDescriptor::Value* PipelineDescriptor::findValue(const char* key) const noexcept {
        for (const Value& v : values_) {
            if (v.key == key) { return &v; }
        }
        return nullptr;
    }

    const PipelineDescriptor::TextureUse* PipelineDescriptor::findTexture(const char* key) const noexcept {
        for (const TextureUse& t : textures_) {
            if (t.key == key) { return &t; }
        }
        return nullptr;
    }
}
