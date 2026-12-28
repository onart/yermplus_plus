// 캡처 모듈 yr_gpucapture(spec-65 FC): 엔진 고리가 넘긴 노드·명령을 모아 JSON 파일로 씁니다. 엔진에 링크하지 않고 경계 꼴
// (yr_gpu_capture_abi.h)만 봅니다. JSON·배열은 엔진 소스를 이 모듈에 함께 지어 씁니다(웹 정적판은 앱에 있는 것).
//   목록   노드 자리는 tick 이 도는 차례대로 잡고, 기록 스레드는 자기 노드에만 씁니다(잠금 없음).
//          노드 밖 명령은 「노드 밖」 갈래에 — 앞뒤 노드와의 차례가 남게 노드 목록 사이에 끼웁니다.
//   쓰기   노드 하나씩 글로 바꿔 파일에 잇고 바로 놓습니다. 자원 번호는 이때 처음 나온 차례로 매기고 자원 표는 끝에 씁니다.
//   꼴     { "format", "backend", "capture", "unstable", "nodes": [ 줄마다 노드 하나 ], "resources": [ 줄마다 하나 ], "data": { … } }
//   내용   바이트는 JSON 옆의 .bin 에 오는 대로 잇고(16 바이트 정렬), 노드의 "contents" 가 자리("at")·크기를 가리킵니다. "command" 는 그 노드의
//          명령 줄 번호(없으면 노드 끝의 것). 바로 준 바이트(유니폼 칸)는 같은 것이면 한 번만 씁니다. 못 담은 것은 "missing".
//          "unstable" 은 실행마다 다를 수 있는 값(프레임 번호·병렬 기록) — 두 캡처를 견줄 때 뺍니다.

#include <atomic>
#include <cstdio>
#include <cstring>

#include "../core/yr_array.h"
#include "../core/yr_gpu_capture_abi.h"
#include "../core/yr_hash_map.h"
#include "../core/yr_json.h"

#ifdef _WIN32
#   ifndef WIN32_LEAN_AND_MEAN
#       define WIN32_LEAN_AND_MEAN
#   endif
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#   include <windows.h>
#   include <share.h>
#   define YR_GPUCAPTURE_EXPORT extern "C" __declspec(dllexport)
#else
#   define YR_GPUCAPTURE_EXPORT extern "C" __attribute__((visibility("default")))
#endif

namespace yr::gpucapture {
    namespace {
        constexpr int FORMAT = 2;             // JSON 꼴의 판
        constexpr uint32_t NAME_BYTES = 64;   // 디버그 이름 칸(63 바이트 + 널)
        constexpr uint32_t NO_INDEX = 0xFFFFFFFFu;

        const char* opName(GpuCaptureOp op) {
            switch(op) {
                case GpuCaptureOp::TARGETS: return "targets";
                case GpuCaptureOp::SET_VIEWPORT: return "setViewport";
                case GpuCaptureOp::SET_SCISSOR: return "setScissor";
                case GpuCaptureOp::BIND_PIPELINE: return "bindPipeline";
                case GpuCaptureOp::BIND_SET: return "bindSet";
                case GpuCaptureOp::BIND_TABLE: return "bindTable";
                case GpuCaptureOp::PUSH: return "push";
                case GpuCaptureOp::DRAW: return "draw";
                case GpuCaptureOp::DRAW_INDIRECT: return "drawIndirect";
                case GpuCaptureOp::DRAW_INDIRECT_COUNT: return "drawIndirectCount";
                case GpuCaptureOp::DISPATCH: return "dispatch";
                case GpuCaptureOp::DISPATCH_INDIRECT: return "dispatchIndirect";
                case GpuCaptureOp::MEMORY_BARRIER: return "memoryBarrier";
                case GpuCaptureOp::COPY_MESH: return "copyMesh";
                case GpuCaptureOp::BUILD: return "build";
                case GpuCaptureOp::REFIT: return "refit";
                case GpuCaptureOp::COPY_COLOR: return "copyColor";
                case GpuCaptureOp::COPY_DEPTH: return "copyDepth";
                case GpuCaptureOp::COPY_TEXTURE: return "copyTexture";
                case GpuCaptureOp::COPY_BUFFER: return "copyBuffer";
                case GpuCaptureOp::GENERATE_MIPS: return "generateMips";
                case GpuCaptureOp::LOW_LEVEL: return "lowLevel";
                case GpuCaptureOp::CREATE: return "create";
                case GpuCaptureOp::UPDATE: return "update";
                case GpuCaptureOp::UPDATE_RANGE: return "updateRange";
                case GpuCaptureOp::UPDATE_REGION: return "updateRegion";
                case GpuCaptureOp::TABLE_ADD: return "tableAdd";
                case GpuCaptureOp::TABLE_REPLACE: return "tableReplace";
                case GpuCaptureOp::TABLE_REMOVE: return "tableRemove";
                case GpuCaptureOp::RELEASE: return "release";
                case GpuCaptureOp::READBACK: return "readback";
                case GpuCaptureOp::CAPTURE_RESOURCE: return "captureResource";
                case GpuCaptureOp::ATTACH: return "attach";
                case GpuCaptureOp::COUNT: break;
            }
            return "unknown";
        }

        const char* resourceTypeName(GpuCaptureResourceType type) {
            switch(type) {
                case GpuCaptureResourceType::MESH: return "mesh";
                case GpuCaptureResourceType::UNIFORM_BUFFER: return "uniformBuffer";
                case GpuCaptureResourceType::STORAGE_BUFFER: return "storageBuffer";
                case GpuCaptureResourceType::SAMPLER: return "sampler";
                case GpuCaptureResourceType::TEXTURE: return "texture";
                case GpuCaptureResourceType::COPY_TARGET: return "copyTarget";
                case GpuCaptureResourceType::SHADER: return "shader";
                case GpuCaptureResourceType::PIPELINE: return "pipeline";
                case GpuCaptureResourceType::COMPUTE_PIPELINE: return "computePipeline";
                case GpuCaptureResourceType::SET: return "set";
                case GpuCaptureResourceType::ACCELERATION_STRUCTURE: return "accelerationStructure";
                case GpuCaptureResourceType::TABLE: return "table";
                case GpuCaptureResourceType::PASS: return "pass";
                case GpuCaptureResourceType::PASS_CHAIN: return "passChain";
                case GpuCaptureResourceType::COUNT: break;
            }
            return "unknown";
        }

        const char* contentKindName(GpuCaptureContentKind kind) {
            switch(kind) {
                case GpuCaptureContentKind::COLOR: return "color";
                case GpuCaptureContentKind::DEPTH: return "depth";
                case GpuCaptureContentKind::TEXTURE: return "texture";
                case GpuCaptureContentKind::VERTICES: return "vertices";
                case GpuCaptureContentKind::INDICES: return "indices";
                case GpuCaptureContentKind::BUFFER: return "buffer";
                case GpuCaptureContentKind::INDIRECT: return "indirect";
                case GpuCaptureContentKind::UNIFORM: return "uniform";
                case GpuCaptureContentKind::ATTACHMENT: return "attachment";
            }
            return "unknown";
        }

        const char* nodeKindName(GpuCaptureNodeKind kind) {
            switch(kind) {
                case GpuCaptureNodeKind::PASS: return "pass";
                case GpuCaptureNodeKind::SUBPASS: return "subpass";
                case GpuCaptureNodeKind::PRESENT: return "present";
                case GpuCaptureNodeKind::COMPUTE: return "compute";
                case GpuCaptureNodeKind::TRANSFER: return "transfer";
            }
            return "unknown";
        }

        const char* scopeName(GpuCaptureScope scope) {
            switch(scope) {
                case GpuCaptureScope::FRAME: return "frame";
                case GpuCaptureScope::RANGE: return "range";
                case GpuCaptureScope::GRAPH: return "graph";
                case GpuCaptureScope::RESOURCE: return "resource";
                case GpuCaptureScope::RECENT: return "recent";
            }
            return "unknown";
        }

        struct Arg {
            const char* key;
            GpuCaptureArgKind kind;
            uint32_t count;       // 글·바이트는 바이트 수, UINTS·REALS 는 개수, 자원은 serial
            uint32_t next;        // 같은 명령의 다음 인자
            union {
                uint64_t u;
                int64_t i;
                double real;
                uint64_t offset;  // Node::bytes 안 자리
            };
        };

        struct Command {
            GpuCaptureOp op;
            bool sent, limited;               // limited: 그리기 제한을 넘어 내지 않음
            uint32_t firstArg, lastArg;
        };

        struct Resource {
            uint32_t serial;
            GpuCaptureResourceType type;
            char name[NAME_BYTES];
            uint32_t size[4];
        };

        struct Content {
            GpuCaptureContentKind kind;
            uint32_t command;                // GPU_CAPTURE_NODE_LEVEL 이면 노드에 달림
            uint32_t serial;                 // 자원(0 이면 없음)
            char name[NAME_BYTES];
            char format[32];
            char missing[80];                // 비면 바이트가 있음
            uint32_t width, height, slot, element, mip, layer;
            uint64_t offset, size;
            uint64_t at;                     // .bin 안 자리
        };

        struct Node {
            bool outside = false;            // 노드 밖 갈래
            const Node* during = nullptr;    // 노드 밖 갈래: 이 직렬 노드를 기록하던 중(그 노드 앞에 실려 나감)
            GpuCaptureNodeKind kind = GpuCaptureNodeKind::PASS;
            char name[NAME_BYTES] = {};
            uint32_t run = 0;
            bool inFrame = false, sink = false, parallel = false, lowLevel = false;
            uint32_t index = 0;              // 쓸 때 매긴 번호
            uint32_t frame = 0;              // 이 캡처의 몇 번째 프레임
            std::atomic<bool> recording{ false };
            uint32_t drawLimit = GPU_CAPTURE_NO_DRAW_LIMIT, draws = 0;
            Array<Command> commands;
            Array<Arg> args;
            Array<uint8_t> bytes;
            Array<Resource> resources;       // 이 노드에서 처음 본 것마다 하나(닫기 전에 자원이 죽을 수 있어 그때 복사)
            HashMap<uint32_t, uint32_t> resourceAt;   // serial → resources 자리
            Array<Content> contents;

            void see(const GpuCaptureResource& r);
        };

        /// 바로 준 바이트(유니폼 칸) 하나: 같은 것을 다시 쓰지 않으려고 사본을 듦.
        struct Blob {
            uint64_t at;
            uint32_t next;        // 같은 해시의 다음
            Array<uint8_t> bytes;
        };

        struct Waiting {
            Node* node;
            uint32_t index;
        };

        GpuCaptureHost gHost{};
        Array<Node*> gNodes;                 // 도는 차례
        Node* gSerialNode = nullptr;         // 지금 tick 이 기록 중인 노드
        std::atomic<uint32_t> gRecording{ 0 };   // 아직 닫지 않은 노드 수
        bool gClosing = false;
        Array<char> gFile;
        GpuCaptureScope gScope = GpuCaptureScope::FRAME;
        uint64_t gFrame = 0;
        uint32_t gFrameIndex = 0;            // Node::frame 에 줄 값
        uint32_t gRecentFrames = 0;          // RECENT: 돌려 둘 수
        Array<Node*> gOrphans;               // 버렸으나 아직 기록 중이던 노드(닫히면 지움)
        // ---- 내용 ----
        std::FILE* gData = nullptr;          // .bin(첫 바이트에서 엶)
        Array<char> gDataFile;
        uint64_t gDataBytes = 0;             // 지금까지 쓴 바이트
        uint64_t gReserved = 0, gMaxBytes = 0;
        uint32_t gDropped = 0;               // 상한에 걸려 뺀 수
        bool gDataFailed = false;
        uint32_t gNextContent = 1;           // 캡처를 넘어 다시 쓰지 않음(늦게 온 읽기가 다른 캡처를 채우지 않게)
        HashMap<uint32_t, Waiting> gWaiting;
        Array<Blob> gBlobs;
        HashMap<uint64_t, uint32_t> gBlobAt; // 해시 → gBlobs 자리

        void copyName(char (&out)[NAME_BYTES], const char* name) {
            size_t n = name ? std::strlen(name) : 0;
            if(n > NAME_BYTES - 1) n = NAME_BYTES - 1;
            if(n) std::memcpy(out, name, n);
            out[n] = 0;
        }

        std::FILE* openFile(const char* path) {
#ifdef _WIN32
            wchar_t wide[1024];
            return MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, 1024) ? _wfsopen(wide, L"wb", _SH_DENYWR) : nullptr;
#else
            return std::fopen(path, "wb");
#endif
        }

        void removeFile(const char* path) {
#ifdef _WIN32
            wchar_t wide[1024];
            if(MultiByteToWideChar(CP_UTF8, 0, path, -1, wide, 1024)) DeleteFileW(wide);
#else
            std::remove(path);
#endif
        }

        /// 처음 본 자원이면 그때의 모습을 적어 둠.
        void Node::see(const GpuCaptureResource& r) {
            const uint32_t* at = resourceAt.find(r.serial);
            if(at) {   // 만든 뒤에 이름을 다는 것이 보통이라, 처음 본 때 비어 있었으면 채움
                Resource& s = resources[*at];
                if(!s.name[0]) copyName(s.name, r.name);
                return;
            }
            Resource s{};
            s.serial = r.serial;
            s.type = r.type;
            copyName(s.name, r.name);
            std::memcpy(s.size, r.size, sizeof(s.size));
            resourceAt.tryEmplace(r.serial, uint32_t(resources.size()));
            resources.pushBack(s);
        }

        /// .bin 끝에 잇고 그 자리를 돌려줌.
        uint64_t appendData(const void* data, uint64_t size) {
            if(!gData && !gDataFailed) {
                gData = openFile(gDataFile.data());
                gDataFailed = !gData;
            }
            if(gDataFailed) return 0;
            static const uint8_t ZERO[16] = {};
            const size_t pad = size_t((16 - gDataBytes % 16) % 16);
            gDataFailed = std::fwrite(ZERO, 1, pad, gData) != pad || std::fwrite(data, 1, size_t(size), gData) != size;
            const uint64_t at = gDataBytes + pad;
            gDataBytes = at + size;
            return at;
        }

        /// 기록이 끝난 노드는 지우고 아니면 gOrphans 로.
        void release(Node* n) {
            if(n->recording.load(std::memory_order_acquire)) gOrphans.pushBack(n);
            else delete n;
        }

        void sweepOrphans() {
            size_t kept = 0;
            for(Node* n : gOrphans) {
                if(n->recording.load(std::memory_order_acquire)) gOrphans[kept++] = n;
                else delete n;
            }
            gOrphans.resize(kept);
        }

        void dropAll() {
            if(gData) {   // 끝까지 쓰지 않은 것(다 썼으면 poll 이 먼저 닫음)
                std::fclose(gData);
                gData = nullptr;
                removeFile(gDataFile.data());
            }
            gDataFile = Array<char>();
            gDataBytes = gReserved = 0;
            gDropped = 0;
            gDataFailed = false;
            gWaiting = HashMap<uint32_t, Waiting>();
            gBlobs = Array<Blob>();
            gBlobAt = HashMap<uint64_t, uint32_t>();
            for(Node* n : gNodes) release(n);
            gNodes = Array<Node*>();
            gFile = Array<char>();
            gSerialNode = nullptr;
            gClosing = false;
            gFrameIndex = gRecentFrames = 0;
            sweepOrphans();
        }

        // ---- 고리 ----

        void begin(const GpuCaptureBegin* info) {
            dropAll();
            const size_t n = std::strlen(info->file) + 1;
            gFile.resize(n);
            std::memcpy(gFile.data(), info->file, n);
            // <이름>.json → <이름>.bin, 그 밖의 확장자면 뒤에 붙임
            const size_t stem = n > 5 && std::memcmp(info->file + n - 6, ".json", 5) == 0 ? n - 6 : n - 1;
            gDataFile.resize(stem + 5);
            std::memcpy(gDataFile.data(), info->file, stem);
            std::memcpy(gDataFile.data() + stem, ".bin", 5);
            gMaxBytes = info->maxBytes;
            gScope = info->scope;
            gFrame = info->frame;
            gRecentFrames = info->recentFrames;
        }

        void end() { gClosing = true; }

        void frame(uint64_t sn) {
            if(!gRecentFrames) {
                ++gFrameIndex;
                return;
            }
            gFrame = sn;
            // 빈 프레임은 세지 않음(디바이스를 잃은 뒤의 프레임이 그 앞 것을 밀어내지 않게)
            if(gNodes.empty() || gNodes.back()->frame != gFrameIndex) return;
            ++gFrameIndex;
            size_t old = 0;
            while(old < gNodes.size() && gNodes[old]->frame + gRecentFrames < gFrameIndex) release(gNodes[old++]);
            if(old) gNodes.erase(gNodes.begin(), gNodes.begin() + static_cast<ptrdiff_t>(old));
            sweepOrphans();
        }

        void save(const char* file) {
            const size_t n = std::strlen(file) + 1;
            gFile.resize(n);
            std::memcpy(gFile.data(), file, n);
            gClosing = true;
        }

        void abandon() {   // 기록 중인 노드가 없음
            gRecording.store(0, std::memory_order_relaxed);
            for(Node* n : gNodes) n->recording.store(false, std::memory_order_relaxed);
            for(Node* n : gOrphans) n->recording.store(false, std::memory_order_relaxed);
            dropAll();
        }

        void* nodeOpen(const GpuCaptureNode* info) {
            Node* n = new Node;
            n->kind = info->kind;
            copyName(n->name, info->name);
            n->run = info->run;
            n->inFrame = info->inFrame;
            n->sink = info->sink;
            n->parallel = info->parallel;
            n->drawLimit = info->drawLimit;
            n->frame = gFrameIndex;
            n->recording.store(true, std::memory_order_relaxed);
            gNodes.pushBack(n);
            if(!n->parallel) gSerialNode = n;
            gRecording.fetch_add(1, std::memory_order_relaxed);
            return n;
        }

        void nodeClose(void* node) {
            auto n = static_cast<Node*>(node);
            if(!n->parallel && gSerialNode == n) gSerialNode = nullptr;   // 병렬 노드는 작업 스레드라 건드리지 않음
            n->recording.store(false, std::memory_order_release);   // 이 뒤로 n 은 tick 이 지울 수 있음. 목록 내용을 release·poll 의 acquire 에 넘김
            gRecording.fetch_sub(1, std::memory_order_release);
        }

        GpuCaptureToken commandBegin(void* node, GpuCaptureOp op) {
            Node* n;
            if(node == GPU_CAPTURE_OUTSIDE) {
                n = gNodes.empty() ? nullptr : gNodes.back();
                if(!n || !n->outside || n->during != gSerialNode || n->frame != gFrameIndex) {
                    n = new Node;
                    n->outside = true;
                    n->during = gSerialNode;
                    n->frame = gFrameIndex;
                    gNodes.pushBack(n);
                }
            }
            else n = static_cast<Node*>(node);
            n->commands.pushBack(Command{ op, false, false, NO_INDEX, NO_INDEX });
            GpuCaptureToken t;
            t.node = n;
            t.index = uint32_t(n->commands.size() - 1);
            return t;
        }

        void commandArg(GpuCaptureToken command, const GpuCaptureArg* arg) {
            auto n = static_cast<Node*>(command.node);
            Arg a{};
            a.key = arg->key;
            a.kind = arg->kind;
            a.count = arg->count;
            a.next = NO_INDEX;
            size_t copyBytes = 0;
            switch(arg->kind) {
                case GpuCaptureArgKind::UINT: a.u = arg->u; break;
                case GpuCaptureArgKind::INT: a.i = arg->i; break;
                case GpuCaptureArgKind::REAL: a.real = arg->real; break;
                case GpuCaptureArgKind::TEXT:
                    a.count = arg->pointer ? uint32_t(std::strlen(static_cast<const char*>(arg->pointer))) : 0;
                    copyBytes = a.count;
                    break;
                case GpuCaptureArgKind::BYTES: copyBytes = arg->count; break;
                case GpuCaptureArgKind::UINTS:
                case GpuCaptureArgKind::REALS: copyBytes = size_t(arg->count) * 4; break;
                case GpuCaptureArgKind::RESOURCE:
                case GpuCaptureArgKind::RESOURCES: {
                    auto r = static_cast<const GpuCaptureResource*>(arg->pointer);
                    a.count = r->serial;
                    if(r->serial) n->see(*r);
                    break;
                }
            }
            if(copyBytes) {
                a.offset = n->bytes.size();
                n->bytes.resize(n->bytes.size() + copyBytes);
                std::memcpy(n->bytes.data() + a.offset, arg->pointer, copyBytes);
            }
            const uint32_t at = uint32_t(n->args.size());
            n->args.pushBack(a);
            Command& c = n->commands[command.index];
            if(c.lastArg == NO_INDEX) c.firstArg = at;
            else n->args[c.lastArg].next = at;
            c.lastArg = at;
        }

        void commandSent(GpuCaptureToken command) {
            auto n = static_cast<Node*>(command.node);
            n->commands[command.index].sent = true;
            if(n->commands[command.index].op == GpuCaptureOp::LOW_LEVEL) n->lowLevel = true;
        }

        bool commandDraw(GpuCaptureToken command) {
            auto n = static_cast<Node*>(command.node);
            Command& c = n->commands[command.index];
            const bool go = n->draws++ < n->drawLimit;
            c.sent = go;
            c.limited = !go;
            return go;
        }

        void copyText(char* out, size_t capacity, const char* text) {
            size_t n = text ? std::strlen(text) : 0;
            if(n > capacity - 1) n = capacity - 1;
            if(n) std::memcpy(out, text, n);
            out[n] = 0;
        }

        uint32_t contentAdd(GpuCaptureToken at, const GpuCaptureContent* info, const void* data) {
            auto n = static_cast<Node*>(at.node);
            Content c{};
            c.kind = info->kind;
            c.command = at.index;
            c.serial = info->resource ? info->resource->serial : 0;
            if(c.serial) n->see(*info->resource);
            copyName(c.name, info->name);
            copyText(c.format, sizeof(c.format), info->format);
            copyText(c.missing, sizeof(c.missing), info->missing);
            c.width = info->width;
            c.height = info->height;
            c.slot = info->slot;
            c.element = info->element;
            c.mip = info->mip;
            c.layer = info->layer;
            c.offset = info->offset;
            c.size = info->size;
            // 바로 준 작은 바이트: 이미 쓴 것과 같으면 그 자리를 가리킴
            constexpr uint64_t SHARED_MAX = 65536;
            const bool shared = !info->missing && data && info->size <= SHARED_MAX;
            uint64_t hash = 14695981039346656037ull;
            if(shared) {
                for(uint64_t i = 0; i < info->size; ++i) hash = (hash ^ static_cast<const uint8_t*>(data)[i]) * 1099511628211ull;
                const uint32_t* first = gBlobAt.find(hash);
                for(uint32_t b = first ? *first : NO_INDEX; b != NO_INDEX; b = gBlobs[b].next) {
                    if(gBlobs[b].bytes.size() != info->size || std::memcmp(gBlobs[b].bytes.data(), data, size_t(info->size)) != 0) continue;
                    c.at = gBlobs[b].at;
                    n->contents.pushBack(c);
                    return 0;
                }
            }
            if(!info->missing && info->size > gMaxBytes - gReserved) {
                copyText(c.missing, sizeof(c.missing), "over the size limit");
                ++gDropped;
            }
            if(c.missing[0]) {
                n->contents.pushBack(c);
                return 0;
            }
            gReserved += info->size;
            uint32_t id = 0;
            if(data) {
                c.at = appendData(data, info->size);
                if(shared) {
                    Blob b;
                    b.at = c.at;
                    b.next = NO_INDEX;
                    b.bytes.resize(size_t(info->size));
                    std::memcpy(b.bytes.data(), data, size_t(info->size));
                    if(uint32_t* first = gBlobAt.find(hash)) {
                        b.next = *first;
                        *first = uint32_t(gBlobs.size());
                    }
                    else gBlobAt.tryEmplace(hash, uint32_t(gBlobs.size()));
                    gBlobs.pushBack(static_cast<Blob&&>(b));
                }
            }
            else {
                id = gNextContent++;
                if(!gNextContent) gNextContent = 1;
                gWaiting.tryEmplace(id, Waiting{ n, uint32_t(n->contents.size()) });
            }
            n->contents.pushBack(c);
            return id;
        }

        void contentData(uint32_t id, const void* data, uint64_t size, const char* missing) {
            const Waiting* w = gWaiting.find(id);
            if(!w) return;
            Content& c = w->node->contents[w->index];
            if(!missing && (!data || size != c.size)) missing = "unexpected size";
            if(missing) copyText(c.missing, sizeof(c.missing), missing);
            else c.at = appendData(data, size);
            gWaiting.erase(id);
        }

        // ---- 쓰기 ----

        /// 닫은 캡처를 파일로. 자원 번호는 여기서 처음 나온 차례로.
        class Writer {
        public:
            bool write() {
                file = openFile(gFile.data());
                if(!file) return false;
                Json head = Json::object();
                head["format"] = FORMAT;
                head["backend"] = gHost.backend;
                head["capture"] = scopeName(gScope);
                many = gFrameIndex > 0;
                if(!gNodes.empty()) firstFrame = gNodes[0]->frame;
                if(many) head["frames"] = gNodes.empty() ? 0u : gNodes.back()->frame - firstFrame + 1;
                Json unstable = Json::object();
                unstable["frame"] = static_cast<unsigned long long>(gFrame);
                head["unstable"] = static_cast<Json&&>(unstable);
                const String text = head.dump();
                put(text.cStr(), text.size() - 1);   // 닫는 중괄호는 끝에
                put(",\n\"nodes\":[", 11);
                uint32_t index = 0;
                for(Node* n : gNodes) n->index = index++;
                for(size_t i = 0; i < gNodes.size(); ++i) {
                    line(node(*gNodes[i]), i == 0);
                    // 내용은 바로 놓음(노드 자체는 뒤 갈래의 during 이 가리킬 수 있어 끝까지)
                    gNodes[i]->commands = Array<Command>();
                    gNodes[i]->args = Array<Arg>();
                    gNodes[i]->bytes = Array<uint8_t>();
                    gNodes[i]->resources = Array<Resource>();
                    gNodes[i]->contents = Array<Content>();
                }
                put("\n],\n\"resources\":[", 17);
                for(size_t i = 0; i < resources.size(); ++i) line(resource(resources[i], uint32_t(i)), i == 0);
                put("\n],\n\"data\":", 11);
                Json data = Json::object();
                const char* base = gDataFile.data();
                for(const char* p = base; *p; ++p) if(*p == '/' || *p == '\\') base = p + 1;
                if(gDataBytes) data["file"] = base;
                data["bytes"] = static_cast<unsigned long long>(gDataBytes);
                if(gDropped) {
                    data["dropped"] = gDropped;
                    data["maxBytes"] = static_cast<unsigned long long>(gMaxBytes);
                }
                const String tail = data.dump();
                put(tail.cStr(), tail.size());
                put("}\n", 2);
                const bool ok = !failed && !std::ferror(file);
                return std::fclose(file) == 0 && ok;
            }
            uint32_t commandCount = 0;

        private:
            void put(const char* text, size_t n) { failed = std::fwrite(text, 1, n, file) != n || failed; }

            void line(const Json& j, bool first) {
                const String text = j.dump();
                put(first ? "\n" : ",\n", first ? 1 : 2);
                put(text.cStr(), text.size());
            }

            Json node(const Node& n) {
                Json j = Json::object();
                j["index"] = n.index;
                if(many) j["frame"] = n.frame - firstFrame;
                if(n.drawLimit != GPU_CAPTURE_NO_DRAW_LIMIT) {
                    j["drawLimit"] = n.drawLimit;
                    j["draws"] = n.draws;
                }
                j["kind"] = n.outside ? "outside" : nodeKindName(n.kind);
                if(n.outside) {
                    if(n.during) j["during"] = n.during->index;
                }
                else {
                    j["name"] = n.name;
                    const uint32_t next = uint32_t(runs.size());
                    j["run"] = *runs.tryEmplace(n.run, next).first;
                    j["inFrame"] = n.inFrame;
                    if(n.sink) j["sink"] = true;
                    if(n.lowLevel) j["lowLevel"] = true;
                    Json unstable = Json::object();
                    unstable["parallel"] = n.parallel;
                    j["unstable"] = static_cast<Json&&>(unstable);
                }
                Json list = Json::array();
                for(const Command& c : n.commands) {
                    if(c.op == GpuCaptureOp::LOW_LEVEL) continue;   // 노드 표시로만
                    list.pushBack(command(n, c));
                    ++commandCount;
                }
                j["commands"] = static_cast<Json&&>(list);
                if(!n.contents.empty()) {
                    Json contents = Json::array();
                    for(const Content& c : n.contents) contents.pushBack(content(n, c));
                    j["contents"] = static_cast<Json&&>(contents);
                }
                return j;
            }

            Json content(const Node& n, const Content& c) {
                Json j = Json::object();
                j["kind"] = contentKindName(c.kind);
                if(c.command != GPU_CAPTURE_NODE_LEVEL) {   // 저수준 표시는 줄이 아니므로 그 앞의 수만큼 당김
                    uint32_t line = c.command;
                    for(uint32_t i = 0; i < c.command; ++i) if(n.commands[i].op == GpuCaptureOp::LOW_LEVEL) --line;
                    j["command"] = line;
                }
                if(c.serial) j["resource"] = resourceId(n, c.serial);
                if(c.name[0]) j["name"] = c.name;
                switch(c.kind) {
                    case GpuCaptureContentKind::COLOR: j["slot"] = c.slot; break;
                    case GpuCaptureContentKind::UNIFORM:
                        j["slot"] = c.slot;
                        j["element"] = c.element;
                        break;
                    case GpuCaptureContentKind::DEPTH:
                    case GpuCaptureContentKind::TEXTURE:
                    case GpuCaptureContentKind::VERTICES:
                    case GpuCaptureContentKind::INDICES:
                    case GpuCaptureContentKind::BUFFER:
                    case GpuCaptureContentKind::INDIRECT:
                    case GpuCaptureContentKind::ATTACHMENT: break;
                }
                if(c.format[0]) j["format"] = c.format;
                if(c.width) {
                    j["width"] = c.width;
                    j["height"] = c.height;
                }
                if(c.mip) j["mip"] = c.mip;
                if(c.layer) j["layer"] = c.layer;
                if(c.offset) j["offset"] = static_cast<unsigned long long>(c.offset);
                if(c.size) j["size"] = static_cast<unsigned long long>(c.size);
                if(c.missing[0]) j["missing"] = c.missing;
                else j["at"] = static_cast<unsigned long long>(c.at);
                return j;
            }

            Json command(const Node& n, const Command& c) {
                Json j = Json::object();
                j["op"] = opName(c.op);
                if(c.limited) j["limited"] = true;
                else if(!c.sent) j["skipped"] = true;
                for(uint32_t i = c.firstArg; i != NO_INDEX; i = n.args[i].next) {
                    const Arg& a = n.args[i];
                    const uint8_t* p = n.bytes.data() + (a.kind == GpuCaptureArgKind::UINT || a.kind == GpuCaptureArgKind::INT
                                                         || a.kind == GpuCaptureArgKind::REAL ? 0 : a.offset);
                    switch(a.kind) {
                        case GpuCaptureArgKind::UINT: j[a.key] = static_cast<unsigned long long>(a.u); break;
                        case GpuCaptureArgKind::INT: j[a.key] = static_cast<long long>(a.i); break;
                        case GpuCaptureArgKind::REAL: j[a.key] = a.real; break;
                        case GpuCaptureArgKind::TEXT: j[a.key] = Json(a.count ? reinterpret_cast<const char*>(p) : "", a.count); break;
                        case GpuCaptureArgKind::BYTES: {
                            static const char HEX[] = "0123456789abcdef";
                            Array<char> hex;
                            hex.resize(size_t(a.count) * 2);
                            for(uint32_t k = 0; k < a.count; ++k) {
                                hex[size_t(k) * 2] = HEX[p[k] >> 4];
                                hex[size_t(k) * 2 + 1] = HEX[p[k] & 15];
                            }
                            j[a.key] = Json(a.count ? hex.data() : "", hex.size());
                            break;
                        }
                        case GpuCaptureArgKind::UINTS: {
                            Json v = Json::array();
                            for(uint32_t k = 0; k < a.count; ++k) {
                                uint32_t x;
                                std::memcpy(&x, p + size_t(k) * 4, 4);
                                v.pushBack(Json(x));
                            }
                            j[a.key] = static_cast<Json&&>(v);
                            break;
                        }
                        case GpuCaptureArgKind::REALS: {
                            Json v = Json::array();
                            for(uint32_t k = 0; k < a.count; ++k) {
                                float x;
                                std::memcpy(&x, p + size_t(k) * 4, 4);
                                v.pushBack(Json(x));
                            }
                            j[a.key] = static_cast<Json&&>(v);
                            break;
                        }
                        case GpuCaptureArgKind::RESOURCE: j[a.key] = resourceId(n, a.count); break;
                        case GpuCaptureArgKind::RESOURCES: j[a.key].pushBack(resourceId(n, a.count)); break;
                    }
                }
                return j;
            }

            Json resourceId(const Node& n, uint32_t serial) {
                if(!serial) return Json();
                const Resource& seen = n.resources[*n.resourceAt.find(serial)];
                const uint32_t* at = ids.find(serial);
                if(!at) {
                    ids.tryEmplace(serial, uint32_t(resources.size()));
                    resources.pushBack(seen);
                    return Json(uint32_t(resources.size() - 1));
                }
                Resource& r = resources[*at];
                if(!r.name[0]) std::memcpy(r.name, seen.name, sizeof(r.name));
                return Json(*at);
            }

            Json resource(const Resource& r, uint32_t id) {
                Json j = Json::object();
                j["id"] = id;
                j["type"] = resourceTypeName(r.type);
                j["name"] = r.name;
                static const char* const MESH[4] = { "vertices", "stride", "indices", "indexSize" };
                static const char* const IMAGE[4] = { "width", "height", nullptr, nullptr };
                const char* const* keys = r.type == GpuCaptureResourceType::MESH ? MESH : IMAGE;
                for(int k = 0; k < 4; ++k) if(keys[k] && r.size[k]) j[keys[k]] = r.size[k];
                return j;
            }

            std::FILE* file = nullptr;
            bool failed = false;
            bool many = false;                  // 프레임이 여럿: 노드마다 몇 번째인지
            uint32_t firstFrame = 0;
            HashMap<uint32_t, uint32_t> ids;    // serial → 파일의 자원 번호
            HashMap<uint32_t, uint32_t> runs;   // 엔진의 실행 번호 → 처음 나온 차례
            Array<Resource> resources;
        };

        GpuCapturePoll poll() {
            if(!gClosing) return GpuCapturePoll::IDLE;
            if(gRecording.load(std::memory_order_acquire) != 0 || !gWaiting.empty()) return GpuCapturePoll::CLOSING;
            const size_t nodes = gNodes.size();
            Writer w;
            bool ok = !gDataFailed;
            if(ok && gData) {
                ok = std::fclose(gData) == 0;
                gData = nullptr;
            }
            ok = ok && w.write();
            char text[1200];
            if(ok) std::snprintf(text, sizeof(text), "%u nodes, %u commands, %llu content bytes%s -> %s", unsigned(nodes), unsigned(w.commandCount),
                                 static_cast<unsigned long long>(gDataBytes), gDropped ? " (some over the size limit)" : "", gFile.data());
            else std::snprintf(text, sizeof(text), "cannot write %s", gFile.data());
            gHost.log(text);
            dropAll();
            return ok ? GpuCapturePoll::DONE : GpuCapturePoll::WRITE_FAILED;
        }
    }
}

YR_GPUCAPTURE_EXPORT bool yrGpuCaptureEntry(uint32_t abi, const yr::GpuCaptureHost* host, yr::GpuCaptureHooks* hooks) {
    using namespace yr::gpucapture;
    if(abi != yr::GPU_CAPTURE_ABI || !host || !host->log || !hooks) return false;
    gHost = *host;
    hooks->begin = begin;
    hooks->end = end;
    hooks->poll = poll;
    hooks->frame = frame;
    hooks->save = save;
    hooks->abort = abandon;
    hooks->nodeOpen = nodeOpen;
    hooks->nodeClose = nodeClose;
    hooks->commandBegin = commandBegin;
    hooks->commandArg = commandArg;
    hooks->commandSent = commandSent;
    hooks->commandDraw = commandDraw;
    hooks->contentAdd = contentAdd;
    hooks->contentData = contentData;
    return true;
}
