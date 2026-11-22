#include "yr_gpuprofile.h"
#include "../core/yr_gfx_resource.h"   // GfxReason 값만

#include <cstring>

// 측정 모듈의 GLES 쪽(spec-29 GT ②b, android): 현재 컨텍스트(tick 스레드)에 EXT_disjoint_timer_query 의 GL_TIMESTAMP_EXT
// (glQueryCounterEXT — 노드·구간 앞뒤). GLES 에는 파이프라인 통계 질의가 없어 통계는 없음(PIPELINE_STATISTICS).
// GLES 라이브러리에 링크하지 않고 엔진이 넘긴 함수 주소 얻기(eglGetProcAddress)로 부름. 질의 이름은 처음 쓸 때 만듦.
// disjoint(GL_GPU_DISJOINT_EXT — 전력 상태가 바뀌어 시각이 이어지지 않음): 칸을 마칠 때 읽어 켜져 있으면 기다리는 칸을 모두 버림
// (읽으면 꺼지는 값이라 그 뒤 칸은 새로 시작할 때 버림 표시를 지움).

namespace yr::gpuprofile {
    namespace {
        using GLuint = unsigned int;
        using GLint = int;
        using GLenum = unsigned int;
        using GLsizei = int;
        using GLuint64 = unsigned long long;
        constexpr GLenum TIMESTAMP = 0x8E28, QUERY_COUNTER_BITS = 0x8864, QUERY_RESULT = 0x8866, QUERY_RESULT_AVAILABLE = 0x8867;
        constexpr GLenum GPU_DISJOINT = 0x8FBB, NUM_EXTENSIONS = 0x821D, EXTENSIONS = 0x1F03;

        struct Gles {
            void (*genQueries)(GLsizei, GLuint*) = nullptr;
            void (*deleteQueries)(GLsizei, const GLuint*) = nullptr;
            void (*queryCounter)(GLuint, GLenum) = nullptr;            // glQueryCounterEXT
            void (*getQueryiv)(GLenum, GLenum, GLint*) = nullptr;
            void (*getQueryObjectuiv)(GLuint, GLenum, GLuint*) = nullptr;
            void (*getQueryObjectui64v)(GLuint, GLenum, GLuint64*) = nullptr;   // glGetQueryObjectui64vEXT
            void (*getIntegerv)(GLenum, GLint*) = nullptr;
            const unsigned char* (*getStringi)(GLenum, GLuint) = nullptr;
            void (*flush)() = nullptr;
            GLuint ts[QUERY_COUNT] = {};
            bool started[RING] = {};   // 이 칸의 첫 노드를 열었음(칸을 마치면 내림)
            bool bad[RING] = {};       // disjoint — 이 칸의 값은 버림
        };
        Gles* gl = nullptr;

        template<class F> void load(F& f, void* (*get)(const char*), const char* name) { f = reinterpret_cast<F>(get(name)); }

        void destroy() {
            if(!gl) return;
            if(gl->deleteQueries) for(GLuint& q : gl->ts) if(q) { gl->deleteQueries(1, &q); q = 0; }
            delete gl;
            gl = nullptr;
        }

        bool hasExtension(const char* name) {
            GLint n = 0;
            gl->getIntegerv(NUM_EXTENSIONS, &n);
            for(GLint i = 0; i < n; ++i) {
                const unsigned char* e = gl->getStringi(EXTENSIONS, GLuint(i));
                if(e && std::strcmp(reinterpret_cast<const char*>(e), name) == 0) return true;
            }
            return false;
        }

        bool create(const GpuProfileHost& host, uint32_t* reason, uint32_t* statsReason) {
            destroy();
            *statsReason = uint32_t(GfxReason::PIPELINE_STATISTICS);   // GLES 에는 파이프라인 통계 질의가 없음
            if(!host.glGetProcAddress) {
                *reason = uint32_t(GfxReason::NOT_IMPLEMENTED);
                return false;
            }
            gl = new Gles();
            load(gl->genQueries, host.glGetProcAddress, "glGenQueries");
            load(gl->deleteQueries, host.glGetProcAddress, "glDeleteQueries");
            load(gl->getQueryiv, host.glGetProcAddress, "glGetQueryiv");
            load(gl->getQueryObjectuiv, host.glGetProcAddress, "glGetQueryObjectuiv");
            load(gl->getIntegerv, host.glGetProcAddress, "glGetIntegerv");
            load(gl->getStringi, host.glGetProcAddress, "glGetStringi");
            load(gl->flush, host.glGetProcAddress, "glFlush");
            if(!gl->genQueries || !gl->deleteQueries || !gl->getQueryiv || !gl->getQueryObjectuiv || !gl->getIntegerv || !gl->getStringi || !gl->flush
               || !hasExtension("GL_EXT_disjoint_timer_query")) {
                destroy();
                *reason = uint32_t(GfxReason::TIMESTAMP_QUERY);
                return false;
            }
            load(gl->queryCounter, host.glGetProcAddress, "glQueryCounterEXT");
            load(gl->getQueryObjectui64v, host.glGetProcAddress, "glGetQueryObjectui64vEXT");
            GLint bits = 0;
            if(gl->queryCounter) gl->getQueryiv(TIMESTAMP, QUERY_COUNTER_BITS, &bits);
            if(!gl->queryCounter || !gl->getQueryObjectui64v || bits == 0) {   // 확장은 있어도 시각 질의를 못 함(경과 시간만 되는 구현)
                destroy();
                *reason = uint32_t(GfxReason::TIMESTAMP_QUERY);
                return false;
            }
            GLint disjoint = 0;
            gl->getIntegerv(GPU_DISJOINT, &disjoint);   // 지난 값을 비움
            *reason = 0;
            return true;
        }

        void reset(void*, uint32_t node) {   // GL 질의는 비우지 않고 다시 씀. 칸의 첫 노드면 버림 표시를 지움
            const uint32_t slot = node / MAX_NODES;
            if(!gl->started[slot]) {
                gl->started[slot] = true;
                gl->bad[slot] = false;
            }
        }

        /// 칸을 마침(프레임 끝): 내보내고 disjoint 를 봄 — 켜졌으면 아직 읽지 않은 칸은 모두 버림.
        void slotDone(uint32_t slot) {
            gl->flush();
            gl->started[slot] = false;
            GLint disjoint = 0;
            gl->getIntegerv(GPU_DISJOINT, &disjoint);
            if(disjoint) for(bool& b : gl->bad) b = true;
        }

        void write(void*, uint32_t query, bool) {
            if(!gl->ts[query]) gl->genQueries(1, &gl->ts[query]);
            gl->queryCounter(gl->ts[query], TIMESTAMP);
        }

        void statsBegin(void*, uint32_t, GpuProfileKind) {}
        void statsEnd(void*, uint32_t, GpuProfileKind) {}

        bool ready(GLuint q, GLuint64* v) {
            if(!q) return false;
            GLuint available = 0;
            gl->getQueryObjectuiv(q, QUERY_RESULT_AVAILABLE, &available);
            if(!available) return false;
            gl->getQueryObjectui64v(q, QUERY_RESULT, v);
            return true;
        }

        bool readMs(uint32_t first, float* ms) {
            if(gl->bad[first / QUERIES_PER_FRAME]) return false;
            GLuint64 a = 0, b = 0;
            if(!ready(gl->ts[first], &a) || !ready(gl->ts[first + 1], &b)) return false;
            *ms = float(double(b - a) / 1.0e6);   // GL_TIMESTAMP_EXT 는 ns
            return true;
        }

        bool readStats(uint32_t, uint64_t[STAT_COUNT]) { return false; }
        bool statsFor(GpuProfileKind) { return false; }
    }

    extern const Backend GLES_BACKEND;
    const Backend GLES_BACKEND = { "opengles3", create, destroy, reset, write, statsBegin, statsEnd, nullptr, slotDone, readMs, readStats, statsFor, true, 0, nullptr, nullptr, nullptr, nullptr };
}
