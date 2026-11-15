#include "yr_pipeline_descriptor.h"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace yr {

    PipelineDescriptor::Result PipelineDescriptor::parse(const char* text, size_t size, PipelineDescriptor* out, uint32_t* lineOut) {
        static const char* const SEMANTICS[VERTEX_SEMANTIC_COUNT] = { "POSITION", "NORMAL", "TANGENT", "TEXCOORD0", "TEXCOORD1", "COLOR0", "JOINTS0", "WEIGHTS0" };
        struct TypeName { const char* name; VertexType type; uint32_t scalar; };
        static const TypeName TYPES[7] = {
            { "F32", VertexType::F32, 4 }, { "I8", VertexType::I8, 1 }, { "I16", VertexType::I16, 2 }, { "I32", VertexType::I32, 4 },
            { "U8", VertexType::U8, 1 }, { "U16", VertexType::U16, 2 }, { "U32", VertexType::U32, 4 },
        };

        PipelineDescriptor d;
        bool hasName = false, hasVertex = false, hasDoubleSided = false, hasSamplers = false;
        Array<uint32_t> blockLines, slotLines;   // 끝 검사(MISSING)의 줄 번호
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
            const String key(text + b, ke - b);
            // 값 칸들(공백·탭으로 나눔)
            Array<String> f;
            for (size_t i = eq + 1; i < end;) {
                while (i < end && (text[i] == ' ' || text[i] == '\t')) { ++i; }
                size_t j = i;
                while (j < end && text[j] != ' ' && text[j] != '\t') { ++j; }
                if (j > i) { f.emplaceBack(text + i, j - i); }
                i = j;
            }

            if (key == "name") {
                if (hasName) { return fail(Result::DUPLICATE); }
                if (f.size() != 1) { return fail(Result::SYNTAX); }
                d.name_ = std::move(f[0]);
                hasName = true;
            }
            else if (key == "vertex") {
                if (hasVertex) { return fail(Result::DUPLICATE); }
                if (f.empty()) { return fail(Result::SYNTAX); }
                for (const String& e : f) {
                    const size_t c = e.find(':'), x = e.rfind('x');
                    if (c == String::NPOS || x == String::NPOS || x < c) { return fail(Result::SYNTAX); }
                    const String sem = e.substr(0, c), n = e.substr(x + 1);
                    String fmt = e.substr(c + 1, x - c - 1);
                    uint32_t s = VERTEX_SEMANTIC_COUNT;
                    for (uint32_t k = 0; k < VERTEX_SEMANTIC_COUNT; ++k) {
                        if (sem == SEMANTICS[k]) { s = k; }
                    }
                    if (s == VERTEX_SEMANTIC_COUNT) { return fail(Result::UNKNOWN_KEY); }
                    bool normalized = false;
                    if (!fmt.empty() && fmt.back() == 'N') { normalized = true; fmt.popBack(); }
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
                v.key = std::move(f[0]);
                const String& t = f[1];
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
                if (v.type == MaterialValueType::STRING) { v.text = std::move(f[2]); }
                else if (v.type == MaterialValueType::BOOL) {
                    if (f[2] == "0" || f[2] == "false") { v.integer = 0; }
                    else if (f[2] == "1" || f[2] == "true") { v.integer = 1; }
                    else { return fail(Result::BAD_VALUE); }
                }
                else if (v.type == MaterialValueType::INT) {
                    char* e = nullptr;
                    const long n = std::strtol(f[2].cStr(), &e, 10);
                    if (!e || *e || n < INT32_MIN || n > INT32_MAX) { return fail(Result::BAD_VALUE); }
                    v.integer = int32_t(n);
                }
                else {
                    for (size_t k = 0; k < want; ++k) {
                        char* e = nullptr;
                        const float x = std::strtof(f[2 + k].cStr(), &e);
                        if (!e || *e || !std::isfinite(x)) { return fail(Result::BAD_VALUE); }
                        v.number[k] = x;
                    }
                }
                for (const Value& o : d.values_) {
                    if (o.key == v.key) { return fail(Result::DUPLICATE); }
                }
                d.values_.pushBack(std::move(v));
            }
            else if (key == "texture") {
                if (f.size() != 3) { return fail(Result::SYNTAX); }
                TextureUse u;
                u.key = std::move(f[0]);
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
                d.textures_.pushBack(std::move(u));
            }
            else if (key == "alpha") {
                if (f.empty()) { return fail(Result::SYNTAX); }
                for (const String& m : f) {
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
            else if (key == "pass") {
                if (f.empty()) { return fail(Result::SYNTAX); }
                Pass ps;
                ps.kind = std::move(f[0]);
                for (const Pass& o : d.passes_) {
                    if (o.kind == ps.kind) { return fail(Result::DUPLICATE); }
                }
                static const char* const PASS_KEYS[16] = { "vertex", "fragment", "srgb", "clusterVertex", "clusterFragment", "clusterSrgb", "depth",
                                                           "depthWrite", "blend", "cull", "front", "topology", "bias", "colorWrite", "sort", "alpha" };
                bool seen[16] = {};
                for (size_t i = 1; i < f.size(); ++i) {
                    const size_t e = f[i].find('=');
                    if (e == String::NPOS || e == 0 || e + 1 == f[i].size()) { return fail(Result::SYNTAX); }
                    const String k = f[i].substr(0, e);
                    String v = f[i].substr(e + 1);
                    uint32_t ki = 16;
                    for (uint32_t n = 0; n < 16; ++n) {
                        if (k == PASS_KEYS[n]) { ki = n; }
                    }
                    if (ki == 16) { return fail(Result::UNKNOWN_KEY); }
                    if (seen[ki]) { return fail(Result::DUPLICATE); }
                    seen[ki] = true;
                    if (k == "vertex") { ps.vertex = std::move(v); }
                    else if (k == "fragment") { if (v != "none") { ps.fragment = std::move(v); } }
                    else if (k == "srgb") { ps.srgbFragment = std::move(v); }
                    else if (k == "clusterVertex") { ps.clusterVertex = std::move(v); }
                    else if (k == "clusterFragment") { ps.clusterFragment = std::move(v); }
                    else if (k == "clusterSrgb") { ps.clusterSrgbFragment = std::move(v); }
                    else if (k == "depth") {
                        static const char* const OPS[8] = { "NEVER", "LESS", "EQUAL", "LTE", "GREATER", "NE", "GTE", "ALWAYS" };
                        if (v == "off") { ps.depthTest = false; }
                        else {
                            uint32_t op = 8;
                            for (uint32_t n = 0; n < 8; ++n) {
                                if (v == OPS[n]) { op = n; }
                            }
                            if (op == 8) { return fail(Result::UNKNOWN_KEY); }
                            ps.depthCompare = CompareOp(op);
                        }
                    }
                    else if (k == "depthWrite") {
                        if (v == "yes") { ps.depthWrite = true; }
                        else if (v == "no") { ps.depthWrite = false; }
                        else { return fail(Result::BAD_VALUE); }
                    }
                    else if (k == "blend") {
                        if (v == "overwrite") { ps.blend = AlphaBlend::overwrite(); }
                        else if (v == "normal") { ps.blend = AlphaBlend::normal(); }
                        else if (v == "pma") { ps.blend = AlphaBlend::pma(); }
                        else if (v == "add") {
                            ps.blend = AlphaBlend{ BlendOperator::ADD, BlendOperator::ADD, BlendFactor::ONE, BlendFactor::ONE, BlendFactor::ONE, BlendFactor::ONE };
                        }
                        else { return fail(Result::UNKNOWN_KEY); }
                    }
                    else if (k == "cull") {
                        if (v == "back") { ps.cull = Culling::BACK; }
                        else if (v == "front") { ps.cull = Culling::FRONT; }
                        else if (v == "none") { ps.cull = Culling::NONE; }
                        else { return fail(Result::UNKNOWN_KEY); }
                    }
                    else if (k == "front") {
                        if (v == "cw") { ps.frontFace = FrontFace::CLOCKWISE; }
                        else if (v == "ccw") { ps.frontFace = FrontFace::COUNTER_CLOCKWISE; }
                        else { return fail(Result::UNKNOWN_KEY); }
                    }
                    else if (k == "topology") {
                        if (v == "triangles") { ps.topology = Topology::TRIANGLE_LIST; }
                        else if (v == "triangleStrip") { ps.topology = Topology::TRIANGLE_STRIP; }
                        else if (v == "lines") { ps.topology = Topology::LINE_LIST; }
                        else if (v == "lineStrip") { ps.topology = Topology::LINE_STRIP; }
                        else if (v == "points") { ps.topology = Topology::POINT_LIST; }
                        else { return fail(Result::UNKNOWN_KEY); }
                    }
                    else if (k == "bias") {   // <상수>,<기울기>,<한계>
                        size_t from = 0;
                        for (uint32_t n = 0; n < 3; ++n) {
                            size_t c = v.find(',', from);
                            if ((n < 2) != (c != String::NPOS)) { return fail(Result::SYNTAX); }
                            if (c == String::NPOS) { c = v.size(); }
                            const String num = v.substr(from, c - from);
                            char* e2 = nullptr;
                            const float x = std::strtof(num.cStr(), &e2);
                            if (num.empty() || !e2 || *e2 || !std::isfinite(x)) { return fail(Result::BAD_VALUE); }
                            ps.depthBias[n] = x;
                            from = c + 1;
                        }
                    }
                    else if (k == "colorWrite") {
                        uint8_t m = 0;
                        if (v != "0") {
                            for (char ch : v) {
                                if (ch == 'r') { m |= COLOR_WRITE_R; }
                                else if (ch == 'g') { m |= COLOR_WRITE_G; }
                                else if (ch == 'b') { m |= COLOR_WRITE_B; }
                                else if (ch == 'a') { m |= COLOR_WRITE_A; }
                                else { return fail(Result::BAD_VALUE); }
                            }
                        }
                        ps.colorWriteMask = m;
                    }
                    else if (k == "sort") {
                        if (v == "front") { ps.sort = SORT_FRONT_TO_BACK; }
                        else if (v == "back") { ps.sort = SORT_BACK_TO_FRONT; }
                        else if (v == "none") { ps.sort = SORT_NONE; }
                        else { return fail(Result::UNKNOWN_KEY); }
                    }
                    else {   // alpha=<OPAQUE,MASK,BLEND 의 쉼표 목록>
                        uint8_t m = 0;
                        size_t from = 0;
                        while (from <= v.size()) {
                            size_t c = v.find(',', from);
                            if (c == String::NPOS) { c = v.size(); }
                            const String a = v.substr(from, c - from);
                            if (a == "OPAQUE") { m |= ALPHA_OPAQUE; }
                            else if (a == "MASK") { m |= ALPHA_MASK; }
                            else if (a == "BLEND") { m |= ALPHA_BLEND; }
                            else { return fail(Result::UNKNOWN_KEY); }
                            from = c + 1;
                        }
                        ps.alphaModes = m;
                    }
                }
                if (ps.vertex.empty()) { return fail(Result::MISSING); }
                if (!ps.srgbFragment.empty() && ps.fragment.empty()) { return fail(Result::BAD_VALUE); }
                if ((!ps.clusterVertex.empty() || !ps.clusterSrgbFragment.empty()) && ps.clusterFragment.empty()) { return fail(Result::BAD_VALUE); }
                d.passes_.pushBack(std::move(ps));
            }
            else if (key == "block") {
                if (f.size() != 2) { return fail(Result::SYNTAX); }
                BlockMember m;
                if (f[0] != "-") { m.key = std::move(f[0]); }
                uint32_t align = 4, bytes = 4;
                if (f[1] == "float") { m.type = MaterialValueType::FLOAT; }
                else if (f[1] == "vec2") { m.type = MaterialValueType::VEC2; align = 8; bytes = 8; }
                else if (f[1] == "vec3") { m.type = MaterialValueType::VEC3; align = 16; bytes = 12; }
                else if (f[1] == "vec4") { m.type = MaterialValueType::VEC4; align = 16; bytes = 16; }
                else if (f[1] == "int") { m.type = MaterialValueType::INT; }
                else if (f[1] == "bool") { m.type = MaterialValueType::BOOL; }
                else { return fail(Result::UNKNOWN_KEY); }
                if (!m.key.empty()) {
                    for (const BlockMember& o : d.block_) {
                        if (o.key == m.key) { return fail(Result::DUPLICATE); }
                    }
                }
                m.offset = (d.blockSize_ + align - 1) / align * align;   // std140: 스칼라 4, vec2 8, vec3·vec4 16
                if (m.offset + bytes > 0xFFFF) { return fail(Result::BAD_VALUE); }
                d.blockSize_ = m.offset + bytes;
                d.block_.pushBack(std::move(m));
                blockLines.pushBack(lineNo);
            }
            else if (key == "slot") {
                if (f.size() != 2) { return fail(Result::SYNTAX); }
                Slot sl;
                sl.key = std::move(f[0]);
                if (f[1] == "white") { sl.fallback = FALLBACK_WHITE; }
                else if (f[1] == "black") { sl.fallback = FALLBACK_BLACK; }
                else if (f[1] == "normal") { sl.fallback = FALLBACK_NORMAL; }
                else { return fail(Result::UNKNOWN_KEY); }
                for (const Slot& o : d.slots_) {
                    if (o.key == sl.key) { return fail(Result::DUPLICATE); }
                }
                d.slots_.pushBack(std::move(sl));
                slotLines.pushBack(lineNo);
            }
            else if (key == "samplers") {
                if (hasSamplers) { return fail(Result::DUPLICATE); }
                if (f.size() != 1) { return fail(Result::SYNTAX); }
                char* e = nullptr;
                const long n = std::strtol(f[0].cStr(), &e, 10);
                if (f[0].empty() || !e || *e || n < 0 || n > 16) { return fail(Result::BAD_VALUE); }
                d.samplers_ = uint32_t(n);
                hasSamplers = true;
            }
            else if (key == "compute") { ++d.compute_; }   // 자리만(머리 주석)
            else { return fail(Result::UNKNOWN_KEY); }
            at = next;
        }
        for (size_t i = 0; i < d.block_.size(); ++i) {
            if (d.block_[i].key.empty()) { continue; }
            const Value* v = d.findValue(d.block_[i].key.cStr());
            if (!v || v->type != d.block_[i].type) { lineNo = blockLines[i]; return fail(Result::MISSING); }
        }
        for (size_t i = 0; i < d.slots_.size(); ++i) {
            if (!d.findTexture(d.slots_[i].key.cStr())) { lineNo = slotLines[i]; return fail(Result::MISSING); }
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
