// 캡처 모듈 yr_gpucapture(spec-65 FC): 엔진 고리가 넘긴 노드·명령을 모아 JSON 파일로 씁니다. 엔진에 링크하지 않고 경계 꼴
// (yr_gpu_capture_abi.h)만 봅니다. JSON·배열은 엔진 소스를 이 모듈에 함께 지어 씁니다(웹 정적판은 앱에 있는 것).
//   목록   노드 자리는 tick 이 도는 차례대로 잡고, 기록 스레드는 자기 노드에만 씁니다(잠금 없음).
//          노드 밖 명령은 「노드 밖」 갈래에 — 앞뒤 노드와의 차례가 남게 노드 목록 사이에 끼웁니다.
//   쓰기   노드 하나씩 글로 바꿔 파일에 잇고 바로 놓습니다. 자원 번호는 이때 처음 나온 차례로 매기고 자원 표는 끝에 씁니다.
//   꼴     { "format", "backend", "capture", "unstable", "nodes": [ 줄마다 노드 하나 ], "resources": [ 줄마다 하나 ] }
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
#   define YR_GPUCAPTURE_EXPORT extern "C"
#endif

namespace yr::gpucapture {
    namespace {
        constexpr int FORMAT = 1;             // JSON 꼴의 판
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
            bool sent;
            uint32_t firstArg, lastArg;
        };

        struct Resource {
            uint32_t serial;
            GpuCaptureResourceType type;
            char name[NAME_BYTES];
            uint32_t size[4];
        };

        struct Node {
            bool outside = false;            // 노드 밖 갈래
            const Node* during = nullptr;    // 노드 밖 갈래: 이 직렬 노드를 기록하던 중(그 노드 앞에 실려 나감)
            GpuCaptureNodeKind kind = GpuCaptureNodeKind::PASS;
            char name[NAME_BYTES] = {};
            uint32_t run = 0;
            bool inFrame = false, sink = false, parallel = false, lowLevel = false;
            uint32_t index = 0;              // 쓸 때 매긴 번호
            Array<Command> commands;
            Array<Arg> args;
            Array<uint8_t> bytes;
            Array<Resource> resources;       // 이 노드에서 처음 본 것마다 하나(닫기 전에 자원이 죽을 수 있어 그때 복사)
            HashMap<uint32_t, uint32_t> resourceAt;   // serial → resources 자리
        };

        GpuCaptureHost gHost{};
        Array<Node*> gNodes;                 // 도는 차례
        Node* gSerialNode = nullptr;         // 지금 tick 이 기록 중인 노드
        std::atomic<uint32_t> gRecording{ 0 };   // 아직 닫지 않은 노드 수
        bool gClosing = false;
        Array<char> gFile;
        GpuCaptureScope gScope = GpuCaptureScope::FRAME;
        uint64_t gFrame = 0;

        void copyName(char (&out)[NAME_BYTES], const char* name) {
            size_t n = name ? std::strlen(name) : 0;
            if(n > NAME_BYTES - 1) n = NAME_BYTES - 1;
            if(n) std::memcpy(out, name, n);
            out[n] = 0;
        }

        void dropAll() {
            for(Node* n : gNodes) delete n;
            gNodes = Array<Node*>();
            gFile = Array<char>();
            gSerialNode = nullptr;
            gRecording.store(0, std::memory_order_relaxed);
            gClosing = false;
        }

        // ---- 고리 ----

        void begin(const GpuCaptureBegin* info) {
            dropAll();
            const size_t n = std::strlen(info->file) + 1;
            gFile.resize(n);
            std::memcpy(gFile.data(), info->file, n);
            gScope = info->scope;
            gFrame = info->frame;
        }

        void end() { gClosing = true; }

        void* nodeOpen(const GpuCaptureNode* info) {
            Node* n = new Node;
            n->kind = info->kind;
            copyName(n->name, info->name);
            n->run = info->run;
            n->inFrame = info->inFrame;
            n->sink = info->sink;
            n->parallel = info->parallel;
            gNodes.pushBack(n);
            if(!n->parallel) gSerialNode = n;
            gRecording.fetch_add(1, std::memory_order_relaxed);
            return n;
        }

        void nodeClose(void* node) {
            auto n = static_cast<Node*>(node);
            if(!n->parallel) gSerialNode = nullptr;   // 병렬 노드는 작업 스레드라 건드리지 않음
            gRecording.fetch_sub(1, std::memory_order_release);   // 목록 내용을 poll 의 acquire 에 넘김
        }

        GpuCaptureToken commandBegin(void* node, GpuCaptureOp op) {
            Node* n;
            if(node == GPU_CAPTURE_OUTSIDE) {
                n = gNodes.empty() ? nullptr : gNodes.back();
                if(!n || !n->outside || n->during != gSerialNode) {
                    n = new Node;
                    n->outside = true;
                    n->during = gSerialNode;
                    gNodes.pushBack(n);
                }
            }
            else n = static_cast<Node*>(node);
            n->commands.pushBack(Command{ op, false, NO_INDEX, NO_INDEX });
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
                    if(!r->serial) break;
                    const uint32_t* at = n->resourceAt.find(r->serial);
                    if(!at) {
                        Resource s{};
                        s.serial = r->serial;
                        s.type = r->type;
                        copyName(s.name, r->name);
                        std::memcpy(s.size, r->size, sizeof(s.size));
                        n->resourceAt.tryEmplace(r->serial, uint32_t(n->resources.size()));
                        n->resources.pushBack(s);
                    }
                    else {   // 만든 뒤에 이름을 다는 것이 보통이라, 처음 본 때 비어 있었으면 채움
                        Resource& s = n->resources[*at];
                        if(!s.name[0]) copyName(s.name, r->name);
                    }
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

        // ---- 쓰기 ----

        /// 닫은 캡처를 파일로. 자원 번호는 여기서 처음 나온 차례로.
        class Writer {
        public:
            bool write() {
#ifdef _WIN32
                wchar_t wide[1024];
                file = MultiByteToWideChar(CP_UTF8, 0, gFile.data(), -1, wide, 1024) ? _wfsopen(wide, L"wb", _SH_DENYWR) : nullptr;
#else
                file = std::fopen(gFile.data(), "wb");
#endif
                if(!file) return false;
                Json head = Json::object();
                head["format"] = FORMAT;
                head["backend"] = gHost.backend;
                head["capture"] = scopeName(gScope);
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
                }
                put("\n],\n\"resources\":[", 17);
                for(size_t i = 0; i < resources.size(); ++i) line(resource(resources[i], uint32_t(i)), i == 0);
                put("\n]}\n", 4);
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
                return j;
            }

            Json command(const Node& n, const Command& c) {
                Json j = Json::object();
                j["op"] = opName(c.op);
                if(!c.sent) j["skipped"] = true;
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
            HashMap<uint32_t, uint32_t> ids;    // serial → 파일의 자원 번호
            HashMap<uint32_t, uint32_t> runs;   // 엔진의 실행 번호 → 처음 나온 차례
            Array<Resource> resources;
        };

        GpuCapturePoll poll() {
            if(!gClosing) return GpuCapturePoll::IDLE;
            if(gRecording.load(std::memory_order_acquire) != 0) return GpuCapturePoll::CLOSING;
            const size_t nodes = gNodes.size();
            Writer w;
            const bool ok = w.write();
            char text[1200];
            if(ok) std::snprintf(text, sizeof(text), "%u nodes, %u commands -> %s", unsigned(nodes), unsigned(w.commandCount), gFile.data());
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
    hooks->abort = dropAll;
    hooks->nodeOpen = nodeOpen;
    hooks->nodeClose = nodeClose;
    hooks->commandBegin = commandBegin;
    hooks->commandArg = commandArg;
    hooks->commandSent = commandSent;
    return true;
}
