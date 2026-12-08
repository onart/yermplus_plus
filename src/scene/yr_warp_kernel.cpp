#include "yr_warp_kernel.h"

#include "../core/yr_json.h"

#include <cstdio>
#include <cstring>

namespace yr {

    WarpKernelResult parseWarpKernel(const char* text, size_t size, WarpKernel* out, size_t* errorOffset) {
        *out = WarpKernel();
        const Json file = Json::parse(text, size, false, errorOffset);
        if (file.isDiscarded()) { return WarpKernelResult::BAD_JSON; }
        const Json* format = file.find("format");
        if (!file.isObject() || !format || !format->isString() || std::strcmp(format->asString(), "yr.warpkernel") != 0) { return WarpKernelResult::BAD_FORMAT; }
        const Json* version = file.find("version");
        if (!version || !version->isInteger() || version->asInt64() != 1) { return WarpKernelResult::BAD_VERSION; }

        // 키: 둘 이상, 크기는 양수.
        const Json* keys = file.find("keys");
        if (!keys || !keys->isArray() || keys->size() < 2) { return WarpKernelResult::BAD_KEYS; }
        WarpKernel k;
        for (size_t i = 0; i < keys->size(); ++i) {
            const Json& kj = keys->at(i);
            const Json* id = kj.find("id");
            const Json* sz = kj.find("size");
            if (!kj.isObject() || !id || !id->isString() || !sz || !sz->isArray() || sz->size() != 2 || !sz->at(0).isUnsigned() || !sz->at(1).isUnsigned() ||
                sz->at(0).asUint64() == 0 || sz->at(1).asUint64() == 0 || sz->at(0).asUint64() > 65536 || sz->at(1).asUint64() > 65536) {
                return WarpKernelResult::BAD_KEYS;
            }
            WarpKernelKey key;
            size_t n = 0;
            const char* s = id->asString(&n);
            key.id = String(s, n);
            s = kj.value("image", "");
            key.image = String(s);
            key.width = uint32_t(sz->at(0).asUint64());
            key.height = uint32_t(sz->at(1).asUint64());
            const Json* off = kj.find("offset");
            if (off && off->isArray() && off->size() == 2 && off->at(0).isNumber() && off->at(1).isNumber()) {
                key.offsetX = off->at(0).asFloat();
                key.offsetY = off->at(1).asFloat();
            }
            key.hash = String(kj.value("hash", ""));
            k.keys.pushBack(static_cast<WarpKernelKey&&>(key));
        }
        const uint32_t keyCount = uint32_t(k.keys.size());

        // 전역 섞기(편집 몫이지만 엔진이 씀).
        const Json* blend = file.find("blend");
        if (blend && blend->isObject()) {
            k.blend.threshold = blend->value("threshold", -1.0f);
            k.blend.blur = blend->value("blur", -1.0f);
        }

        // 굽힌 몫: regions[] 와 outer. 영역·바깥 커널 차례로 선을 붙입니다(차례 = 파일 순서, 정렬은 끝에).
        const Json* baked = file.find("baked");
        if (!baked || !baked->isObject()) { return WarpKernelResult::BAD_BAKED; }
        const Json* regions = baked->find("regions");
        const Json* outer = baked->find("outer");
        if ((regions && !regions->isArray()) || (outer && !outer->isObject())) { return WarpKernelResult::BAD_BAKED; }
        const size_t regionCount = regions ? regions->size() : 0;
        for (size_t r = 0; r < regionCount + (outer ? 1u : 0u); ++r) {
            const bool isOuter = r == regionCount;
            const Json& rj = isOuter ? *outer : regions->at(r);
            const Json* lines = rj.find("lines");
            if (!rj.isObject() || !lines || !lines->isArray()) { return WarpKernelResult::BAD_BAKED; }
            WarpKernelRegion region;
            if (isOuter) {
                region.id = "outer";
                k.outerBorder = rj.value("border", true);
            }
            else {
                const Json* id = rj.find("id");
                const Json* z = rj.find("z");
                if (!id || !id->isString() || !z || !z->isInteger()) { return WarpKernelResult::BAD_BAKED; }
                size_t n = 0;
                const char* s = id->asString(&n);
                region.id = String(s, n);
                region.z = int32_t(z->asInt64());
            }
            const Json* rb = rj.find("blend");
            if (rb && rb->isObject()) {
                region.blend.threshold = rb->value("threshold", -1.0f);
                region.blend.blur = rb->value("blur", -1.0f);
            }
            region.firstLine = uint32_t(k.lines.size());
            for (size_t l = 0; l < lines->size(); ++l) {
                const Json& lj = lines->at(l);
                const Json* role = lj.find("role");
                const Json* pts = lj.find("points");
                if (!lj.isObject() || !role || !role->isString() || !pts || !pts->isArray() || pts->size() < 2) { return WarpKernelResult::BAD_BAKED; }
                WarpKernelLine line;
                const char* rs = role->asString();
                if (std::strcmp(rs, "boundary") == 0) { line.role = WarpKernelRole::BOUNDARY; }
                else if (std::strcmp(rs, "inner") == 0) { line.role = WarpKernelRole::INNER; }
                else if (std::strcmp(rs, "pin") == 0) { line.role = WarpKernelRole::PIN; }
                else if (std::strcmp(rs, "border") == 0) { line.role = WarpKernelRole::BORDER; }
                else { return WarpKernelResult::BAD_BAKED; }
                line.closed = lj.value("closed", false);
                const Json* flat = lj.find("flat");
                if (flat) {
                    if (!flat->isArray()) { return WarpKernelResult::BAD_BAKED; }
                    for (size_t f = 0; f < flat->size(); ++f) {
                        if (!flat->at(f).isUnsigned() || flat->at(f).asUint64() >= keyCount || keyCount > 32) { return WarpKernelResult::BAD_BAKED; }
                        line.flatKeys |= 1u << uint32_t(flat->at(f).asUint64());
                    }
                }
                line.pair = String(lj.value("pair", ""));
                line.firstPoint = uint32_t(k.points.size() / (size_t(keyCount) * 2));
                line.count = uint32_t(pts->size());
                for (size_t p = 0; p < pts->size(); ++p) {
                    const Json& pj = pts->at(p);
                    if (!pj.isArray() || pj.size() != size_t(keyCount) * 2) { return WarpKernelResult::BAD_BAKED; }
                    for (size_t c = 0; c < pj.size(); ++c) {
                        if (!pj.at(c).isNumber()) { return WarpKernelResult::BAD_BAKED; }
                        k.points.pushBack(pj.at(c).asFloat());
                    }
                }
                k.lines.pushBack(static_cast<WarpKernelLine&&>(line));
            }
            region.lineCount = uint32_t(k.lines.size()) - region.firstLine;
            if (isOuter) {
                k.outer = static_cast<WarpKernelRegion&&>(region);
                k.hasOuter = true;
            }
            else { k.regions.pushBack(static_cast<WarpKernelRegion&&>(region)); }
        }
        // z 오름차순, 같은 z 는 파일 순서(끼워 넣기 정렬 — 안정).
        for (size_t i = 1; i < k.regions.size(); ++i) {
            WarpKernelRegion moving = static_cast<WarpKernelRegion&&>(k.regions[i]);
            size_t j = i;
            while (j > 0 && k.regions[j - 1].z > moving.z) {
                k.regions[j] = static_cast<WarpKernelRegion&&>(k.regions[j - 1]);
                --j;
            }
            k.regions[j] = static_cast<WarpKernelRegion&&>(moving);
        }

        // stamp: 편집 몫을 다시 세어 baked.stamp 와 견줌.
        k.stamp = warpKernelStamp(file);
        char want[32];
        std::snprintf(want, sizeof(want), "fnv1a64:%016llx", static_cast<unsigned long long>(k.stamp));
        k.stale = std::strcmp(baked->value("stamp", ""), want) != 0;
        *out = static_cast<WarpKernel&&>(k);
        return WarpKernelResult::OK;
    }

    uint64_t warpKernelStamp(const Json& file) {
        Json edit = file;
        edit.erase("baked");
        const String text = edit.dump();
        uint64_t h = 1469598103934665603ull;
        for (size_t i = 0; i < text.size(); ++i) {
            h ^= uint64_t(uint8_t(text.data()[i]));
            h *= 1099511628211ull;
        }
        return h;
    }

}
