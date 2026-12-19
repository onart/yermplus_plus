// 팩 도움 함수(spec-51 JR6d) — ScriptRuntime::loadPackUnits. 설명은 yr_script_runtime.h 「팩 도움 함수」.
// 플랫폼 파일 층(팩 읽기·앱 쓰기 폴더)을 쓰므로 런타임 본체(yr_script_runtime.cpp)와 따로 둡니다(본체만 쓰는 시험은 이 층 없이 링크).
#include "yr_script_runtime.h"

#include "../core/yr_log.h"
#include "../platform/yr_file.h"
#include "../platform/yr_storage.h"

namespace yr {

    uint32_t ScriptRuntime::loadPackUnits(const ScriptPackUnit* units, uint32_t count, StringView cacheDir) {
        uint32_t loaded = 0;
        for (uint32_t i = 0; i < count; i++) {
            const ScriptPackUnit& pu = units[i];
            if (pu.name.empty() || !pu.permissions) { continue; }
            String lower;
            for (char c : pu.name) { lower.pushBack(c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c); }
            const String asset = String("scripts/") + lower.view() + ".yrscript";
            ScriptUnit* u = addUnit(pu.name, *pu.permissions);
            const Array<uint8_t> bytes = readAsset(AssetType::SCRIPT, asset.cStr());
            if (bytes.empty()) {
                const String line = String("script unit '") + pu.name + "': not in the attached packs (" + asset.view() + ")\n";
                detail::logLine(line.cStr(), LogLevel::FAILURE);
                continue;
            }
            String cachePath;
            if (!cacheDir.empty()) {
                cachePath = String(cacheDir);
                if (cachePath.view().back() != '/') { cachePath.pushBack('/'); }
                cachePath += lower.view();
                cachePath += ".yrscache";
            }
            bool ok = u->addBundle(bytes.data(), bytes.size());
            if (ok && !cachePath.empty()) {
                Array<uint8_t> cache;
                if (readFile(cachePath.cStr(), &cache)) { u->setCache(cache.data(), cache.size()); }
            }
            ok = ok && load(u);
            if (!ok) {
                for (const String& d : u->diagnostics()) {
                    const String line = String("script unit '") + pu.name + "': " + d.view() + "\n";
                    detail::logLine(line.cStr(), LogLevel::FAILURE);
                }
                continue;
            }
            ++loaded;
            if (!cachePath.empty() && !u->fromCache()) {
                Array<uint8_t> cache;
                if (!u->saveCache(&cache) || !writeFileAtomic(cachePath.cStr(), cache.data(), cache.size())) {
                    const String line = String("script unit '") + pu.name + "': cache not written (" + cachePath.view() + ")\n";
                    detail::logLine(line.cStr(), LogLevel::WARNING);
                }
            }
        }
        return loaded;
    }
}
