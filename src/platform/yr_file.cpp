#include "yr_file_internal.h"
#include "../core/yr_log.h"

#include <zstd/zstd.h>
#include <lz4/lz4.h>

#include "../core/yr_algorithm.h"
#include <cstring>
#include "../core/yr_unique_ptr.h"
#include <mutex>
#include "../core/yr_map.h"
#include "../core/yr_string.h"
#include "../shaders/yr_shader_format.h"

// 전 플랫폼 공통: AssetStream(낱개 파일·팩 안 창·메모리 창), 애셋 팩 붙이기·찾기·풀기.
// 낱개 파일 원시 동작은 플랫폼 구현(yr_file_internal.h)이 냅니다.

namespace yr {

    namespace {
        thread_local AssetReason tlsReason = AssetReason::NONE;

        /// AssetStream 의 상태. file 이 있으면 파일의 [base, base + size) 창, 없으면 메모리 [memory, memory + size).
        struct StreamState {
            void* file = nullptr;
            const uint8_t* memory = nullptr;
            int64_t base = 0;
            int64_t size = 0;
            int64_t pos = 0;
        };

        /// 붙인 팩 하나. 표는 붙일 때 복사해 두고(검사를 마친 것), 영역 바이트는 읽을 때마다 꺼냅니다.
        struct AttachedPack {
            /// 파일 팩이면 assets/ 아래 경로, 메모리 팩이면 비어 있음.
            String file;
            const uint8_t* memory = nullptr;
            Array<PackBundle> bundles;
            Array<PackRegion> regions;
            Array<PackEntry> entries;
            Array<char> paths;
        };

        /// 붙인 순서 = 찾는 순서. 떼지 않으므로 원소의 주소는 프로그램 끝까지 그대로입니다(다시 붙이기는 그 원소의 표만 잠금 안에서 바꿈).
        std::mutex packGuard;
        Array<UniquePtr<AttachedPack>> packs;

        /// n 바이트를 다 채울 때까지 읽습니다(android 는 한 번에 덜 줄 수 있음).
        bool readFull(void* file, void* dst, size_t n) {
            size_t done = 0;
            while (done < n) {
                const size_t got = detail::readAssetFile(file, static_cast<uint8_t*>(dst) + done, n - done);
                if (got == 0) { return false; }
                done += got;
            }
            return true;
        }

        /// (type, 접은 경로) 를 붙인 팩들에서 찾습니다. 찾으면 항목과 그 영역·출처(파일 경로 또는 메모리)를 잠금 안에서 복사해 돌려줍니다
        /// (다시 붙이기가 표를 바꿔도 읽는 쪽이 옛 표의 원소를 가리키지 않게).
        bool findEntry(AssetType type, const String& folded, PackEntry* entry, PackRegion* region, String* file, const uint8_t** memory) {
            std::lock_guard<std::mutex> lock(packGuard);
            for (const UniquePtr<AttachedPack>& p : packs) {
                const char* paths = p->paths.data();
                auto it = yr::lowerBound(p->entries.begin(), p->entries.end(), 0, [&](const PackEntry& e, int) {
                    if (e.type != type) { return e.type < type; }
                    const size_t common = yr::min<size_t>(e.pathLength, folded.size());
                    const int c = std::memcmp(paths + e.pathOffset, folded.data(), common);
                    if (c != 0) { return c < 0; }
                    return e.pathLength < folded.size();
                });
                if (it != p->entries.end() && it->type == type && it->pathLength == folded.size()
                    && std::memcmp(paths + it->pathOffset, folded.data(), folded.size()) == 0) {
                    *entry = *it;
                    *region = p->regions[it->region];
                    *file = p->file.clone();
                    *memory = p->memory;
                    return true;
                }
            }
            return false;
        }

        String foldPath(const char* path) {
            String s(path ? path : "");
            for (char& c : s) {
                if (c >= 'A' && c <= 'Z') { c = static_cast<char>(c - 'A' + 'a'); }
            }
            return s;
        }
    }

    namespace detail {
        void setAssetReason(AssetReason r) { tlsReason = r; }
    }

    AssetReason lastAssetReason() { return tlsReason; }

    // ---------------------------------------------------------------- 팩 붙이기

    namespace {
        /// 머리와 표를 받아 검사하고 팩을 붙입니다. tables 는 PackFileHeader 바로 뒤부터 경로 글자 표 끝까지입니다.
        /// changed 가 있으면 붙이지 않고 같은 파일 경로로 붙인 팩의 표를 바꿉니다(reattachAssetPack — 바뀐 항목을 changed 에).
        bool attachChecked(UniquePtr<AttachedPack> pack, const PackFileHeader& h, uint64_t actualSize, const uint8_t* tables,
                           Array<PackChange>* changed = nullptr) {
            if (h.fileSize != actualSize) {
                LOGWITH("Asset pack size mismatch:", h.fileSize, actualSize);
                detail::setAssetReason(AssetReason::BAD_PACK);
                return false;
            }
            const uint64_t tableEnd = sizeof(PackFileHeader) + uint64_t(h.bundleCount) * sizeof(PackBundle)
                + uint64_t(h.regionCount) * sizeof(PackRegion) + uint64_t(h.entryCount) * sizeof(PackEntry) + h.pathBytes;
            pack->bundles.resize(h.bundleCount);
            pack->regions.resize(h.regionCount);
            pack->entries.resize(h.entryCount);
            pack->paths.resize(h.pathBytes);
            const uint8_t* q = tables;
            if (h.bundleCount) { std::memcpy(pack->bundles.data(), q, h.bundleCount * sizeof(PackBundle)); }
            q += size_t(h.bundleCount) * sizeof(PackBundle);
            if (h.regionCount) { std::memcpy(pack->regions.data(), q, h.regionCount * sizeof(PackRegion)); }
            q += size_t(h.regionCount) * sizeof(PackRegion);
            if (h.entryCount) { std::memcpy(pack->entries.data(), q, h.entryCount * sizeof(PackEntry)); }
            q += size_t(h.entryCount) * sizeof(PackEntry);
            if (h.pathBytes) { std::memcpy(pack->paths.data(), q, h.pathBytes); }

            const char* paths = pack->paths.data();
            // 글자 표 안의 [offset, offset + length) 가 NUL 로 끝나는지
            auto stringOk = [&](uint32_t offset, uint32_t length) {
                return uint64_t(offset) + length < h.pathBytes && paths[uint64_t(offset) + length] == '\0';
            };
            const char* bad = nullptr;
            // 묶음은 영역을 차례로 나눠 가짐(겹침·틈 없음). 뒤에 남는 영역은 아래 주인 검사에 걸립니다.
            uint32_t nextRegion = 0;
            for (uint32_t b = 0; b < h.bundleCount && !bad; ++b) {
                const PackBundle& d = pack->bundles[b];
                if (!stringOk(d.nameOffset, d.nameLength)) { bad = "bundle name"; }
                else if (d.firstRegion != nextRegion || uint64_t(d.firstRegion) + d.regionCount > h.regionCount) { bad = "bundle regions"; }
                nextRegion += d.regionCount;
            }
            for (uint32_t r = 0; r < h.regionCount && !bad; ++r) {
                const PackRegion& g = pack->regions[r];
                const PackBundle* owner = g.bundle < h.bundleCount ? &pack->bundles[g.bundle] : nullptr;
                if (uint32_t(g.codec) >= PACK_CODEC_COUNT) { bad = "region codec"; }
                else if (!owner || r < owner->firstRegion || r >= owner->firstRegion + owner->regionCount) { bad = "region bundle"; }
                else if (g.offset < tableEnd || g.offset > actualSize || g.storedSize > actualSize - g.offset) { bad = "region range"; }
                else if (g.codec == PackCodec::NONE && g.storedSize != g.rawSize) { bad = "region size"; }
            }
            for (uint32_t i = 0; i < h.entryCount && !bad; ++i) {
                const PackEntry& e = pack->entries[i];
                if (uint32_t(e.type) >= ASSET_TYPE_COUNT) { bad = "entry type"; break; }
                if (e.region >= h.regionCount) { bad = "entry region"; break; }
                const PackRegion& g = pack->regions[e.region];
                if (e.offset > g.rawSize || e.size > g.rawSize - e.offset) { bad = "entry range"; break; }
                if (!stringOk(e.pathOffset, e.pathLength)) { bad = "entry path"; break; }
                for (uint32_t k = 0; k < e.pathLength; ++k) {
                    const char c = paths[e.pathOffset + k];
                    if (c >= 'A' && c <= 'Z') { bad = "entry path case"; break; }
                }
                if (bad || i == 0) { continue; }
                // 앞 항목보다 엄격히 뒤여야 함(정렬·겹침 없음)
                const PackEntry& p = pack->entries[i - 1];
                if (p.type != e.type) {
                    if (p.type > e.type) { bad = "entry order"; }
                    continue;
                }
                const size_t common = yr::min(p.pathLength, e.pathLength);
                const int c = std::memcmp(paths + p.pathOffset, paths + e.pathOffset, common);
                if (c > 0 || (c == 0 && p.pathLength >= e.pathLength)) { bad = "entry order"; }
            }
            if (bad) {
                LOGWITH("Bad asset pack table:", bad);
                detail::setAssetReason(AssetReason::BAD_PACK);
                return false;
            }
            std::lock_guard<std::mutex> lock(packGuard);
            if (!changed) {
                packs.pushBack(std::move(pack));
                detail::setAssetReason(AssetReason::NONE);
                return true;
            }
            // 다시 붙이기: 같은 경로의 팩 자리에 새 표, 내용 해시로 바뀐 것·빠진 것
            AttachedPack* old = nullptr;
            for (const UniquePtr<AttachedPack>& p : packs) {
                if (!p->memory && p->file == pack->file) { old = p.get(); }
            }
            if (!old) {
                detail::setAssetReason(AssetReason::NOT_FOUND);
                return false;
            }
            Map<Pair<uint32_t, String>, uint64_t> before;
            for (const PackEntry& e : old->entries) {
                before[Pair<uint32_t, String>{ uint32_t(e.type), String(old->paths.data() + e.pathOffset, e.pathLength) }] = e.contentHash;
            }
            changed->clear();
            for (const PackEntry& e : pack->entries) {
                const Pair<uint32_t, String> key{ uint32_t(e.type), String(paths + e.pathOffset, e.pathLength) };
                auto it = before.locate(key);
                if (it == before.end() || it->second != e.contentHash) { changed->pushBack(PackChange{ e.type, key.second.clone(), false }); }
                if (it != before.end()) { before.erase(it); }
            }
            for (const auto& kv : before) { changed->pushBack(PackChange{ AssetType(kv.first.first), kv.first.second.clone(), true }); }
            old->bundles = std::move(pack->bundles);
            old->regions = std::move(pack->regions);
            old->entries = std::move(pack->entries);
            old->paths = std::move(pack->paths);
            detail::setAssetReason(AssetReason::NONE);
            return true;
        }

        bool headerOk(const PackFileHeader& h) {
            if (h.magic != PACK_FILE_MAGIC || h.version != PACK_FILE_VERSION) {
                LOGWITH("Not an asset pack or version mismatch:", h.magic, h.version);
                return false;
            }
            if ((h.shaderTargets >> SHADER_TARGET_COUNT) != 0 || h.reserved != 0) {
                LOGWITH("Bad asset pack header (shader targets / reserved):", h.shaderTargets, h.reserved);
                return false;
            }
            return true;
        }

        /// 곁 팩 짝(spec-26): 표지 없는 팩은 늘 됨, 표지 있는 팩은 wanted 가 있고 표지가 그 대상을 다 담을 때만.
        bool shaderTargetsOk(const PackFileHeader& h, uint32_t wanted) {
            if (h.shaderTargets == 0) { return true; }
            if (wanted != 0 && (h.shaderTargets & wanted) == wanted) { return true; }
            LOGWITH("Shader side pack for other shader targets:", h.shaderTargets, "wanted", wanted);
            return false;
        }

        uint64_t tablesSize(const PackFileHeader& h) {
            return uint64_t(h.bundleCount) * sizeof(PackBundle) + uint64_t(h.regionCount) * sizeof(PackRegion)
                + uint64_t(h.entryCount) * sizeof(PackEntry) + h.pathBytes;
        }
    }

    bool attachAssetPack(const char* path) { return attachAssetPack(path, 0); }

    bool attachAssetPack(const char* path, uint32_t shaderTargets) {
        void* f = detail::openAssetFile(path);
        if (!f) {
            detail::setAssetReason(AssetReason::NOT_FOUND);
            return false;
        }
        const uint64_t actual = uint64_t(detail::assetFileSize(f));
        PackFileHeader h{};
        if (actual < sizeof(h) || !readFull(f, &h, sizeof(h))) {
            detail::closeAssetFile(f);
            LOGWITH("Asset pack too small:", path);
            detail::setAssetReason(actual < sizeof(h) ? AssetReason::BAD_PACK : AssetReason::IO);
            return false;
        }
        if (!headerOk(h)) {
            detail::closeAssetFile(f);
            detail::setAssetReason(AssetReason::BAD_PACK);
            return false;
        }
        if (!shaderTargetsOk(h, shaderTargets)) {
            detail::closeAssetFile(f);
            detail::setAssetReason(AssetReason::SHADER_TARGETS);
            return false;
        }
        const uint64_t tsize = tablesSize(h);
        if (tsize > actual - sizeof(h)) {
            detail::closeAssetFile(f);
            LOGWITH("Asset pack tables out of range:", path);
            detail::setAssetReason(AssetReason::BAD_PACK);
            return false;
        }
        Array<uint8_t> tables(static_cast<size_t>(tsize));
        const bool ok = readFull(f, tables.data(), tables.size());
        detail::closeAssetFile(f);
        if (!ok) {
            LOGWITH("Failed to read asset pack tables:", path);
            detail::setAssetReason(AssetReason::IO);
            return false;
        }
        auto pack = makeUnique<AttachedPack>();
        pack->file = path;
        return attachChecked(std::move(pack), h, actual, tables.data());
    }

    bool reattachAssetPack(const char* path, Array<PackChange>* changed) {
        Array<PackChange> scratch;
        void* f = detail::openAssetFile(path);
        if (!f) {
            detail::setAssetReason(AssetReason::NOT_FOUND);
            return false;
        }
        const uint64_t actual = uint64_t(detail::assetFileSize(f));
        PackFileHeader h{};
        if (actual < sizeof(h) || !readFull(f, &h, sizeof(h))) {
            detail::closeAssetFile(f);
            LOGWITH("Asset pack too small:", path);
            detail::setAssetReason(actual < sizeof(h) ? AssetReason::BAD_PACK : AssetReason::IO);
            return false;
        }
        if (!headerOk(h)) {
            detail::closeAssetFile(f);
            detail::setAssetReason(AssetReason::BAD_PACK);
            return false;
        }
        // 다시 붙이기는 개발 판(툴)만 씀 — 곁 팩(표지 있음)은 받지 않습니다
        if (!shaderTargetsOk(h, 0)) {
            detail::closeAssetFile(f);
            detail::setAssetReason(AssetReason::SHADER_TARGETS);
            return false;
        }
        const uint64_t tsize = tablesSize(h);
        if (tsize > actual - sizeof(h)) {
            detail::closeAssetFile(f);
            LOGWITH("Asset pack tables out of range:", path);
            detail::setAssetReason(AssetReason::BAD_PACK);
            return false;
        }
        Array<uint8_t> tables(static_cast<size_t>(tsize));
        const bool ok = readFull(f, tables.data(), tables.size());
        detail::closeAssetFile(f);
        if (!ok) {
            LOGWITH("Failed to read asset pack tables:", path);
            detail::setAssetReason(AssetReason::IO);
            return false;
        }
        auto pack = makeUnique<AttachedPack>();
        pack->file = path;
        return attachChecked(std::move(pack), h, actual, tables.data(), changed ? changed : &scratch);
    }

    bool attachAssetPack(const void* data, size_t size) {
        PackFileHeader h{};
        if (!data || size < sizeof(h)) {
            LOGWITH("Asset pack too small:", size);
            detail::setAssetReason(AssetReason::BAD_PACK);
            return false;
        }
        std::memcpy(&h, data, sizeof(h));
        if (!headerOk(h) || tablesSize(h) > size - sizeof(h)) {
            detail::setAssetReason(AssetReason::BAD_PACK);
            return false;
        }
        // 메모리 팩(임베드)은 벗기지 않음 — 곁 팩(표지 있음)은 파일로만 붙입니다
        if (!shaderTargetsOk(h, 0)) {
            detail::setAssetReason(AssetReason::SHADER_TARGETS);
            return false;
        }
        auto pack = makeUnique<AttachedPack>();
        pack->memory = static_cast<const uint8_t*>(data);
        const uint8_t* tables = pack->memory + sizeof(h);
        return attachChecked(std::move(pack), h, size, tables);
    }

    // ---------------------------------------------------------------- 팩에서 읽기

    Array<uint8_t> readAsset(AssetType type, const char* path) {
        const String folded = foldPath(path);
        PackEntry e{};
        PackRegion g{};
        String file;
        const uint8_t* memory = nullptr;
        if (!findEntry(type, folded, &e, &g, &file, &memory)) {
            LOGWITH("Asset not found in packs:", uint32_t(type), folded);
            detail::setAssetReason(AssetReason::NOT_FOUND);
            return {};
        }
        if (g.storedSize > SIZE_MAX || g.rawSize > SIZE_MAX) {
            LOGWITH("Asset pack region too large:", folded);
            detail::setAssetReason(AssetReason::TOO_LARGE);
            return {};
        }
        Array<uint8_t> out(static_cast<size_t>(e.size));

        // 압축 안 함: 애셋 바이트만 바로 꺼냅니다.
        if (g.codec == PackCodec::NONE) {
            if (memory) {
                if (e.size) { std::memcpy(out.data(), memory + g.offset + e.offset, out.size()); }
            }
            else {
                void* f = detail::openAssetFile(file.cStr());
                const bool ok = f && detail::seekAssetFile(f, int64_t(g.offset + e.offset)) && readFull(f, out.data(), out.size());
                if (f) { detail::closeAssetFile(f); }
                if (!ok) {
                    LOGWITH("Failed to read asset from pack:", file, folded);
                    detail::setAssetReason(AssetReason::IO);
                    return {};
                }
            }
            detail::setAssetReason(AssetReason::NONE);
            return out;
        }

        // 압축 영역: 영역을 통째로 꺼내 풉니다. 애셋이 영역 전체면 결과에 바로 풉니다.
        Array<uint8_t> stored;
        const uint8_t* src = nullptr;
        if (memory) {
            src = memory + g.offset;
        }
        else {
            stored.resize(static_cast<size_t>(g.storedSize));
            void* f = detail::openAssetFile(file.cStr());
            const bool ok = f && detail::seekAssetFile(f, int64_t(g.offset)) && readFull(f, stored.data(), stored.size());
            if (f) { detail::closeAssetFile(f); }
            if (!ok) {
                LOGWITH("Failed to read asset pack region:", file, e.region);
                detail::setAssetReason(AssetReason::IO);
                return {};
            }
            src = stored.data();
        }
        const bool whole = e.size == g.rawSize;   // 범위 검사를 거쳤으므로 offset 은 0
        Array<uint8_t> raw;
        if (!whole) { raw.resize(static_cast<size_t>(g.rawSize)); }
        uint8_t* dst = whole ? out.data() : raw.data();
        const size_t rawSize = static_cast<size_t>(g.rawSize);
        bool ok = false;
        if (g.codec == PackCodec::LZ4) {
            // LZ4 블록은 양쪽 크기가 int 안이어야 합니다(도구가 지킴). 넘으면 깨진 것으로 봅니다.
            if (g.storedSize <= 0x7FFFFFFFu && g.rawSize <= 0x7FFFFFFFu) {
                const int n = LZ4_decompress_safe(reinterpret_cast<const char*>(src), reinterpret_cast<char*>(dst),
                                                  int(g.storedSize), int(rawSize));
                ok = n >= 0 && size_t(n) == rawSize;
            }
        }
        else if (g.codec == PackCodec::ZSTD) {
            const size_t n = ZSTD_decompress(dst, rawSize, src, static_cast<size_t>(g.storedSize));
            ok = !ZSTD_isError(n) && n == rawSize;
        }
        else {
            YR_DEBUG_ALERT("unknown pack codec", uint32_t(g.codec));
            detail::setAssetReason(AssetReason::BAD_PACK);
            return {};
        }
        if (!ok) {
            LOGWITH("Failed to decompress asset pack region:", e.region, folded);
            detail::setAssetReason(AssetReason::DECOMPRESS);
            return {};
        }
        if (!whole && e.size) { std::memcpy(out.data(), raw.data() + e.offset, out.size()); }
        detail::setAssetReason(AssetReason::NONE);
        return out;
    }

    // ---------------------------------------------------------------- AssetStream

    AssetStream AssetStream::open(const char* path) {
        void* f = detail::openAssetFile(path);
        if (!f) {
            detail::setAssetReason(AssetReason::NOT_FOUND);
            return {};
        }
        auto s = makeUnique<StreamState>();
        s->file = f;
        s->size = detail::assetFileSize(f);
        detail::setAssetReason(AssetReason::NONE);
        return AssetStream(s.release());
    }

    AssetStream AssetStream::open(AssetType type, const char* path) {
        const String folded = foldPath(path);
        PackEntry e{};
        PackRegion g{};
        String file;
        const uint8_t* memory = nullptr;
        if (!findEntry(type, folded, &e, &g, &file, &memory)) {
            LOGWITH("Asset not found in packs:", uint32_t(type), folded);
            detail::setAssetReason(AssetReason::NOT_FOUND);
            return {};
        }
        if (g.codec != PackCodec::NONE) {
            LOGWITH("Cannot stream an asset in a compressed pack region:", folded);
            detail::setAssetReason(AssetReason::COMPRESSED_REGION);
            return {};
        }
        if (g.offset + e.offset + e.size > uint64_t(INT64_MAX)) {
            detail::setAssetReason(AssetReason::TOO_LARGE);
            return {};
        }
        auto s = makeUnique<StreamState>();
        s->size = int64_t(e.size);
        if (memory) {
            s->memory = memory + g.offset + e.offset;
        }
        else {
            s->file = detail::openAssetFile(file.cStr());
            s->base = int64_t(g.offset + e.offset);
            if (!s->file || !detail::seekAssetFile(s->file, s->base)) {
                if (s->file) { detail::closeAssetFile(s->file); }
                LOGWITH("Failed to open asset pack for streaming:", file);
                detail::setAssetReason(AssetReason::IO);
                return {};
            }
        }
        detail::setAssetReason(AssetReason::NONE);
        return AssetStream(s.release());
    }

    size_t AssetStream::read(void* dst, size_t n) {
        if (!*this || n == 0) { return 0; }
        auto s = static_cast<StreamState*>(get());
        const uint64_t left = uint64_t(s->size - s->pos);
        if (n > left) { n = static_cast<size_t>(left); }
        if (n == 0) { return 0; }
        size_t got = 0;
        if (s->file) {
            while (got < n) {
                const size_t k = detail::readAssetFile(s->file, static_cast<uint8_t*>(dst) + got, n - got);
                if (k == 0) { break; }
                got += k;
            }
        }
        else {
            std::memcpy(dst, s->memory + s->pos, n);
            got = n;
        }
        s->pos += int64_t(got);
        return got;
    }

    bool AssetStream::seek(int64_t offset) {
        if (!*this) { return false; }
        auto s = static_cast<StreamState*>(get());
        if (offset < 0 || offset > s->size) { return false; }
        if (s->file && !detail::seekAssetFile(s->file, s->base + offset)) { return false; }
        s->pos = offset;
        return true;
    }

    int64_t AssetStream::tell() const {
        return *this ? static_cast<StreamState*>(get())->pos : 0;
    }

    int64_t AssetStream::size() const {
        return *this ? static_cast<StreamState*>(get())->size : 0;
    }

    void AssetStream::disposeValue() {
        auto s = static_cast<StreamState*>(get());
        if (s->file) { detail::closeAssetFile(s->file); }
        delete s;
    }
}
