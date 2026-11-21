#include "lab_material.h"

#include "../../src/core/yr_material_format.h"
#include "../../src/core/yr_string.h"
#include <cstdlib>
#include <cstring>

namespace yr::lab {

    bool labMaterialIsText(const Array<uint8_t>& bytes) {
        if (bytes.size() < 4) { return true; }
        uint32_t magic = 0;
        std::memcpy(&magic, bytes.data(), 4);
        return magic != MATERIAL_FILE_MAGIC;
    }

    bool labMaterialParseText(const Array<uint8_t>& bytes, LabMaterialStaged* out, uint32_t* detail) {
        out->text = true;
        const String text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        const char* p = text.cStr();
        for (int i = 0; i < 9; ++i) {
            char* end = nullptr;
            out->values[i] = std::strtof(p, &end);
            if (end == p) { *detail = 1; return false; }
            p = end;
        }
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') { ++p; }
        const char* w = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') { ++p; }
        const StringView word(w, size_t(p - w));
        if (word == "BLENDED") { out->blended = true; }
        else if (!word.empty()) { *detail = 2; return false; }
        return true;
    }

    bool labMaterialBuildText(const LitPipeline& lit, const LabMaterialStaged& s, LabMaterial* out, uint32_t* detail) {
        const float* v = s.values;
        const bool ok = out->create(lit, s.blended ? LitMode::BLENDED : LitMode::SOLID) && out->setBaseColor(vec4(v[0], v[1], v[2], v[3])) &&
                        out->setMetallic(v[4]) && out->setRoughness(v[5]) && out->setEmissive(vec3(v[6], v[7], v[8]));
        *detail = ok ? 0 : 3;
        return ok;
    }
}
