#include "yr_gpuprofile.h"
#include "../core/yr_gfx_resource.h"   // GfxReason 값만

#define GL_GLEXT_PROTOTYPES
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>   // glGetQueryObjectui64vEXT
#include <cstring>

// 측정 모듈의 WebGL 쪽(spec-29 GT ②c — 웹은 앱에 정적 연결이라 GL 을 바로 부름): 노드마다 EXT_disjoint_timer_query_webgl2 의 경과 시간
// 질의(TIME_ELAPSED_EXT — 앞 자국에서 열고 뒤 자국에서 닫음). 브라우저가 시각 카운터를 주지 않아(Edge: QUERY_COUNTER_BITS 0, 2026-11-22)
// glQueryCounterEXT 는 쓰지 않습니다. 경과 시간 질의는 겹쳐 열 수 없어 구간은 재지 않음(GPU_PROFILE_SCOPE_IN_PASS — 노드는 차례라 안 겹침).
// 통계 질의는 없음(PIPELINE_STATISTICS). disjoint 는 GLES 쪽과 같음(칸을 마칠 때 읽어 켜졌으면 기다리는 칸을 모두 버림).

namespace yr::gpuprofile {
    namespace {
        constexpr GLenum TIME_ELAPSED = 0x88BF, GPU_DISJOINT = 0x8FBB, QUERY_COUNTER_BITS = 0x8864;

        struct WebGl {
            GLuint elapsed[NODE_COUNT] = {};   // 노드 번호 = 질의 번호
            bool started[RING] = {};
            bool bad[RING] = {};
        };
        WebGl* gl = nullptr;

        void destroy() {
            if(!gl) return;
            for(GLuint& q : gl->elapsed) if(q) { glDeleteQueries(1, &q); q = 0; }
            delete gl;
            gl = nullptr;
        }

        bool hasExtension(const char* name) {
            GLint n = 0;
            glGetIntegerv(GL_NUM_EXTENSIONS, &n);
            for(GLint i = 0; i < n; ++i) {
                const GLubyte* e = glGetStringi(GL_EXTENSIONS, GLuint(i));
                if(e && std::strcmp(reinterpret_cast<const char*>(e), name) == 0) return true;
            }
            return false;
        }

        bool create(const GpuProfileHost&, uint32_t* reason, uint32_t* statsReason) {
            destroy();
            *statsReason = uint32_t(GfxReason::PIPELINE_STATISTICS);
            // emscripten 은 확장 이름 앞에 GL_ 을 붙여 알림
            if(!hasExtension("GL_EXT_disjoint_timer_query_webgl2")) {
                *reason = uint32_t(GfxReason::TIMESTAMP_QUERY);
                return false;
            }
            GLint bits = 0;
            glGetQueryiv(TIME_ELAPSED, QUERY_COUNTER_BITS, &bits);
            if(bits == 0) {
                *reason = uint32_t(GfxReason::TIMESTAMP_QUERY);
                return false;
            }
            gl = new WebGl();
            GLint disjoint = 0;
            glGetIntegerv(GPU_DISJOINT, &disjoint);   // 지난 값을 비움
            *reason = 0;
            return true;
        }

        void reset(void*, uint32_t node) {
            const uint32_t slot = node / MAX_NODES;
            if(!gl->started[slot]) {
                gl->started[slot] = true;
                gl->bad[slot] = false;
            }
        }

        /// 칸을 마침(프레임 끝): 내보냄(GLES 쪽과 같은 까닭 — 화면 표시가 없는 앱은 명령이 GPU 로 가지 않아, 닫은 질의가 다음 내보내기까지
        /// 밀리면 그 사이 쉬는 시간까지 경과 시간에 듦), disjoint 를 봄.
        void slotDone(uint32_t slot) {
            glFlush();
            gl->started[slot] = false;
            GLint disjoint = 0;
            glGetIntegerv(GPU_DISJOINT, &disjoint);
            if(disjoint) for(bool& b : gl->bad) b = true;
        }

        /// 노드 앞뒤만 옴(구간은 공통이 막음 — scopeReason): 앞에서 열고 뒤에서 닫음.
        void write(void*, uint32_t query, bool end) {
            const uint32_t node = query / QUERIES_PER_NODE;
            if(!end) {
                if(!gl->elapsed[node]) glGenQueries(1, &gl->elapsed[node]);
                glBeginQuery(TIME_ELAPSED, gl->elapsed[node]);
            }
            else glEndQuery(TIME_ELAPSED);
        }

        void statsBegin(void*, uint32_t, GpuProfileKind) {}
        void statsEnd(void*, uint32_t, GpuProfileKind) {}

        bool readMs(uint32_t first, float* ms) {
            const uint32_t node = first / QUERIES_PER_NODE;
            if(first % QUERIES_PER_NODE != 0 || gl->bad[node / MAX_NODES]) return false;
            const GLuint q = gl->elapsed[node];
            if(!q) return false;
            GLuint available = 0;
            glGetQueryObjectuiv(q, GL_QUERY_RESULT_AVAILABLE, &available);
            if(!available) return false;
            GLuint64 ns = 0;
            glGetQueryObjectui64vEXT(q, GL_QUERY_RESULT, &ns);
            *ms = float(double(ns) / 1.0e6);
            return true;
        }

        bool readStats(uint32_t, uint64_t[STAT_COUNT]) { return false; }
        bool statsFor(GpuProfileKind) { return false; }
    }

    extern const Backend WEBGL_BACKEND;
    const Backend WEBGL_BACKEND = { "webgl", create, destroy, reset, write, statsBegin, statsEnd, nullptr, slotDone, readMs, readStats, statsFor, false,
                                    uint32_t(GfxReason::GPU_PROFILE_SCOPE_IN_PASS),
                                    nullptr, nullptr, nullptr, nullptr };   // 디버그 이름 없음(③c — WebGL 에 이름·표시 API 가 없음 → GPU_DEBUG_NAMES)
}
