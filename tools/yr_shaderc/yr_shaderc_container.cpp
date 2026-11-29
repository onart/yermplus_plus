#include "yr_shaderc_container.h"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

namespace fs = std::filesystem;

namespace yrsc {

    namespace {

        bool isTextTarget(uint32_t t) {
            return t == static_cast<uint32_t>(yr::ShaderTarget::GLSL) || t == static_cast<uint32_t>(yr::ShaderTarget::ESSL) ||
                   t == static_cast<uint32_t>(yr::ShaderTarget::WGSL) || t == static_cast<uint32_t>(yr::ShaderTarget::ESSL_FETCH);
        }

        void padTo4(yr::Array<uint8_t>* v) {
            while(v->size() % 4) { v->pushBack(0); }
        }

        template<class T>
        void append(yr::Array<uint8_t>* v, const T* data, size_t count) {
            const uint8_t* p = reinterpret_cast<const uint8_t*>(data);
            v->insert(v->end(), p, p + sizeof(T) * count);
        }

        bool readAll(const yr::String& path, yr::Array<uint8_t>* out) {
            std::ifstream f(path.cStr(), std::ios::binary | std::ios::ate);
            if(!f) { return false; }
            const std::streamoff size = f.tellg();
            out->resize(size_t(size));
            f.seekg(0);
            return size == 0 || static_cast<bool>(f.read(reinterpret_cast<char*>(out->data()), size));
        }

        /// --info·--extract 용 최소 검사. 엔진 쪽 검사는 src/shaders/yr_shader_blob.cpp 입니다.
        bool openContainer(const yr::String& path, yr::Array<uint8_t>* bytes, yr::ShaderFileHeader* header) {
            if(!readAll(path, bytes)) {
                std::fprintf(stderr, "%s: 읽을 수 없습니다.\n", path.cStr());
                return false;
            }
            if(bytes->size() < sizeof(yr::ShaderFileHeader)) {
                std::fprintf(stderr, "%s: 너무 짧습니다.\n", path.cStr());
                return false;
            }
            std::memcpy(header, bytes->data(), sizeof(*header));
            if(header->magic != yr::SHADER_FILE_MAGIC || header->version != yr::SHADER_FILE_VERSION ||
               header->resourceOrderHash != yr::SHADER_RESOURCE_ORDER_HASH || header->fileSize != bytes->size()) {
                std::fprintf(stderr, "%s: 매직·형식 버전·순서 해시·크기 중 하나가 맞지 않습니다.\n", path.cStr());
                return false;
            }
            return true;
        }
    }

    yr::Array<uint8_t> buildContainer(const Layout& layout, const TargetBlobs& blobs, uint64_t contentHash, uint32_t inputAttachmentSet,
                                        uint32_t inputAttachmentMask, uint32_t flags) {
        yr::ShaderFileHeader h{};
        h.magic = yr::SHADER_FILE_MAGIC;
        h.version = yr::SHADER_FILE_VERSION;
        h.resourceOrderHash = yr::SHADER_RESOURCE_ORDER_HASH;
        h.stage = static_cast<uint32_t>(layout.stage);
        h.pushConstantSize = layout.pushConstantSize;
        h.contentHashLow = static_cast<uint32_t>(contentHash);
        h.contentHashHigh = static_cast<uint32_t>(contentHash >> 32);
        for(uint32_t s = 0; s < yr::SHADER_SET_COUNT; ++s) { h.sets[s] = layout.sets[s]; }
        h.inputAttachmentSet = inputAttachmentMask ? inputAttachmentSet : 0;
        h.inputAttachmentMask = inputAttachmentMask;
        h.flags = flags;

        yr::Array<uint8_t> body;
        size_t base = sizeof(yr::ShaderFileHeader);
        h.vertexInputCount = static_cast<uint32_t>(layout.vertexInputs.size());
        h.vertexInputOffset = static_cast<uint32_t>(base + body.size());
        append(&body, layout.vertexInputs.data(), layout.vertexInputs.size());
        h.combinedPairCount = static_cast<uint32_t>(blobs.combinedPairs.size());
        h.combinedPairOffset = static_cast<uint32_t>(base + body.size());
        append(&body, blobs.combinedPairs.data(), blobs.combinedPairs.size());
        padTo4(&body);

        for(uint32_t t = 0; t < yr::SHADER_TARGET_COUNT; ++t) {
            if(!(blobs.mask & (1u << t))) { continue; }
            const yr::Array<uint8_t>& b = blobs.blob[t];
            h.blobs[t].offset = static_cast<uint32_t>(base + body.size());
            h.blobs[t].size = static_cast<uint32_t>(b.size());
            body.insert(body.end(), b.begin(), b.end());
            if(isTextTarget(t)) { body.pushBack(0); }
            padTo4(&body);
        }
        h.fileSize = static_cast<uint32_t>(base + body.size());

        yr::Array<uint8_t> out;
        append(&out, &h, 1);
        out.insert(out.end(), body.begin(), body.end());
        return out;
    }

    yr::String makeEmbedHeader(const yr::Array<uint8_t>& bytes, const yr::String& symbol, const yr::String& sourceName) {
        std::ostringstream os;
        os << "// yr_shaderc 가 만든 파일입니다. 고치지 마십시오. 원본: " << sourceName.cStr() << "\n";
        os << "// 바이트는 짝인 .cpp(--source)에 있습니다(묶음의 _embed 정적 라이브러리로 한 번만 컴파일).\n";
        os << "#pragma once\n#include <cstddef>\n\n";
        os << "alignas(8) extern const unsigned char " << symbol.cStr() << "[];\n";
        os << "inline constexpr std::size_t " << symbol.cStr() << "_size = " << bytes.size() << ";\n";
        os << "/// 앞 32 바이트 사본(컴파일 때 머리 검사용 — shaders/test/yr_shader_embed_check.cpp).\n";
        os << "inline constexpr unsigned char " << symbol.cStr() << "_head[] = {";
        static const char HEX[] = "0123456789abcdef";
        for(size_t i = 0; i < bytes.size() && i < 32; ++i) {
            if(i % 16 == 0) { os << "\n    "; }
            os << "0x" << HEX[bytes[i] >> 4] << HEX[bytes[i] & 15] << ',';
        }
        os << "\n};\n";
        const std::string s = os.str();
        return yr::String(s.data(), s.size());
    }

    yr::String makeEmbedSource(const yr::Array<uint8_t>& bytes, const yr::String& symbol, const yr::String& sourceName) {
        std::ostringstream os;
        os << "// yr_shaderc 가 만든 파일입니다. 고치지 마십시오. 원본: " << sourceName.cStr() << "\n";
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

    namespace {
        yr::Array<yr::String> g_abortOutputs;
        yr::String g_abortContext;

        extern "C" void onAbort(int) {
            std::fprintf(stderr, "yr_shaderc: %s 에서 외부 라이브러리가 중단했습니다(SPIRV-Cross 등, Release 판은 이유를 출력하지 않음).\n",
                         g_abortContext.cStr());
            for(const yr::String& p : g_abortOutputs) {
                std::remove(p.cStr());
                std::remove((p + ".tmp").cStr());
            }
            std::fflush(stderr);
            std::_Exit(1);
        }
    }

    void armAbortCleanup(const yr::Array<yr::DeepCopyString>& outputs) {
        g_abortOutputs.clear();
        for(const yr::String& p : outputs) {
            if(!p.empty()) { g_abortOutputs.pushBack(p.clone()); }
        }
        std::signal(SIGABRT, onAbort);
    }

    void setAbortContext(yr::StringView context) { g_abortContext = context; }

    bool printContainer(const yr::String& path) {
        yr::Array<uint8_t> bytes;
        yr::ShaderFileHeader h;
        if(!openContainer(path, &bytes, &h)) { return false; }
        static const char* const STAGES[] = { "vertex", "fragment", "geometry", "tess_control", "tess_evaluation", "compute" };
        static const char* const TYPES[] = { "STATIC_UBO", "DYNAMIC_UBO", "COMBINED_SAMPLER", "INPUT_ATTACHMENT",
                                             "STATIC_STORAGE", "DYNAMIC_STORAGE", "SAMPLED_TEXTURE", "SAMPLER", "STORAGE_TEXTURE",
                                             "ACCELERATION_STRUCTURE", "TEXTURE_TABLE" };
        static_assert(sizeof(TYPES) / sizeof(TYPES[0]) == yr::SHADER_RESOURCE_TYPE_COUNT, "타입 이름");
        static const char* const IMAGE_FORMATS[] = { "none", "rgba8", "r8", "rg8", "rgba16f", "r32f", "r32ui", "r32i", "rg32ui" };
        static_assert(std::size(IMAGE_FORMATS) == size_t(yr::ShaderImageFormat::RG32_UINT) + 1, "ShaderImageFormat");
        static const char* const ACCESSES[] = { "read_write", "read_only", "write_only" };
        std::printf("%s\n", path.cStr());
        std::printf("  stage %s, push %u bytes, content %08x%08x, %u bytes\n", h.stage < 6 ? STAGES[h.stage] : "?", h.pushConstantSize,
                    h.contentHashHigh, h.contentHashLow, h.fileSize);
        for(uint32_t s = 0; s < yr::SHADER_SET_COUNT; ++s) {
            uint32_t binding = 0;
            for(uint32_t t = 0; t < yr::SHADER_RESOURCE_TYPE_COUNT; ++t) {
                const yr::ShaderSetLayout& L = h.sets[s];
                if(!L.count[t]) { continue; }
                std::printf("  set %u binding %u: %-16s x%u", s, binding++, TYPES[t], L.count[t]);
                if(L.d3d11Register[t] != yr::SHADER_NO_REGISTER) { std::printf("  d3d11 %u", L.d3d11Register[t]); }
                if(L.d3d12Register[t] != yr::SHADER_NO_REGISTER) { std::printf("  d3d12 %u", L.d3d12Register[t]); }
                std::printf("\n");
            }
            if(h.sets[s].readonlyStorage) { std::printf("  set %u readonly storage mask %u\n", s, h.sets[s].readonlyStorage); }
            if(h.sets[s].count[uint32_t(yr::ShaderResourceType::STORAGE_TEXTURE)]) {
                uint32_t f = h.sets[s].storageTextureFormat;
                uint32_t a = h.sets[s].storageTextureAccess;
                std::printf("  set %u storage texture %s, %s%s\n", s, f < std::size(IMAGE_FORMATS) ? IMAGE_FORMATS[f] : "?", a < 3 ? ACCESSES[a] : "?",
                            h.sets[s].storageArray ? ", array" : "");
            }
            if(h.sets[s].depthLoadTextures) {
                std::printf("  set %u depth load textures 0x%x\n", s, h.sets[s].depthLoadTextures);
            }
            if(h.sets[s].sampleType) {
                std::printf("  set %u sample type %s\n", s, h.sets[s].sampleType == 1 ? "int" : h.sets[s].sampleType == 2 ? "uint" : "?");
            }
        }
        for(uint32_t i = 0; i < h.vertexInputCount; ++i) {
            yr::ShaderVertexInput v;
            std::memcpy(&v, bytes.data() + h.vertexInputOffset + i * sizeof(v), sizeof(v));
            std::printf("  vertex input location %u: %u x %s\n", v.location, v.components,
                        v.baseType == 0 ? "float" : v.baseType == 1 ? "int" : "uint");
        }
        for(uint32_t i = 0; i < h.combinedPairCount; ++i) {
            yr::ShaderCombinedPair p;
            std::memcpy(&p, bytes.data() + h.combinedPairOffset + i * sizeof(p), sizeof(p));
            std::printf("  pair %u: texture (set %u, binding %u) + sampler (set %u, binding %u) x%u\n", i, p.textureSet, p.textureBinding,
                        p.samplerSet, p.samplerBinding, p.arraySize);
        }
        if(h.inputAttachmentMask) { std::printf("  input attachments: set %u, mask 0x%x\n", h.inputAttachmentSet, h.inputAttachmentMask); }
        if(h.flags & yr::SHADER_FLAG_RAY_QUERY) { std::printf("  ray query (SPIR-V 1.4, DXIL SM 6.5)\n"); }
        static const char* const TARGETS[] = { "spirv", "glsl", "essl", "dxbc", "dxil", "wgsl", "essl_fetch" };
        static_assert(sizeof(TARGETS) / sizeof(TARGETS[0]) == yr::SHADER_TARGET_COUNT, "대상 이름");
        for(uint32_t t = 0; t < yr::SHADER_TARGET_COUNT; ++t) {
            if(h.blobs[t].size) { std::printf("  %-10s %u bytes @ %u\n", TARGETS[t], h.blobs[t].size, h.blobs[t].offset); }
            else { std::printf("  %-10s -\n", TARGETS[t]); }
        }
        return true;
    }

    bool extractBlob(const yr::String& path, yr::ShaderTarget target, const yr::String& outPath) {
        yr::Array<uint8_t> bytes;
        yr::ShaderFileHeader h;
        if(!openContainer(path, &bytes, &h)) { return false; }
        const yr::ShaderBlobRange& r = h.blobs[static_cast<uint32_t>(target)];
        if(!r.size || static_cast<uint64_t>(r.offset) + r.size > bytes.size()) {
            std::fprintf(stderr, "%s: 그 대상의 블롭이 없습니다.\n", path.cStr());
            return false;
        }
        return writeFileAtomic(outPath, bytes.data() + r.offset, r.size);
    }
}
