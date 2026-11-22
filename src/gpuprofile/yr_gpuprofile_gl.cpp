#include "yr_gpuprofile.h"
#include "../core/yr_gfx_resource.h"   // GfxReason 값만

#include <cstring>

#if defined(_WIN32)
#   define YR_GL_API __stdcall
#else
#   define YR_GL_API
#endif

// 측정 모듈의 GL 쪽(spec-29 GT ②a): 현재 컨텍스트(tick 스레드)에 GL_TIMESTAMP(glQueryCounter — 노드·구간 앞뒤), 노드마다 통계 대상 다섯
// (GL 4.6 코어 또는 ARB_pipeline_statistics_query). GL 라이브러리에 링크하지 않고 엔진이 넘긴 함수 주소 얻기로 부름. 질의 이름은 처음 쓸 때 만듦.
// 디버그 이름(③b): KHR_debug(GL 4.3 코어 또는 GL_KHR_debug)가 있을 때 glObjectLabel·glPushDebugGroup/glPopDebugGroup, 없으면 GPU_DEBUG_NAMES.

namespace yr::gpuprofile {
    namespace {
        using GLuint = unsigned int;
        using GLint = int;
        using GLenum = unsigned int;
        using GLsizei = int;
        using GLuint64 = unsigned long long;
        constexpr GLenum TIMESTAMP = 0x8E28, QUERY_RESULT = 0x8866, QUERY_RESULT_AVAILABLE = 0x8867;
        constexpr GLenum MAJOR_VERSION = 0x821B, MINOR_VERSION = 0x821C, NUM_EXTENSIONS = 0x821D, EXTENSIONS = 0x1F03;
        // 통계 대상(STAT_COUNT 차례: 정점·조각·컴퓨트 호출, 클리핑 들어간·뒤 기본 도형)
        constexpr GLenum STAT_TARGETS[STAT_COUNT] = { 0x82F0, 0x82F4, 0x82F5, 0x82F6, 0x82F7 };

        struct Gl {
            void (YR_GL_API* genQueries)(GLsizei, GLuint*) = nullptr;
            void (YR_GL_API* deleteQueries)(GLsizei, const GLuint*) = nullptr;
            void (YR_GL_API* queryCounter)(GLuint, GLenum) = nullptr;
            void (YR_GL_API* getQueryObjectiv)(GLuint, GLenum, GLint*) = nullptr;
            void (YR_GL_API* getQueryObjectui64v)(GLuint, GLenum, GLuint64*) = nullptr;
            void (YR_GL_API* beginQuery)(GLenum, GLuint) = nullptr;
            void (YR_GL_API* endQuery)(GLenum) = nullptr;
            void (YR_GL_API* getIntegerv)(GLenum, GLint*) = nullptr;
            const unsigned char* (YR_GL_API* getStringi)(GLenum, GLuint) = nullptr;
            void (YR_GL_API* flush)() = nullptr;
            void (YR_GL_API* finish)() = nullptr;   // 비교 판
            void (YR_GL_API* objectLabel)(GLenum, GLuint, GLsizei, const char*) = nullptr;           // KHR_debug(③b)
            void (YR_GL_API* pushDebugGroup)(GLenum, GLuint, GLsizei, const char*) = nullptr;
            void (YR_GL_API* popDebugGroup)() = nullptr;
            GLuint ts[QUERY_COUNT] = {};
            GLuint stats[NODE_COUNT][STAT_COUNT] = {};
            bool statsOk = false;
        };
        Gl* gl = nullptr;

        template<class F> void load(F& f, void* (*get)(const char*), const char* name) { f = reinterpret_cast<F>(get(name)); }

        void destroy() {
            if(!gl) return;
            if(gl->deleteQueries) {
                for(GLuint& q : gl->ts) if(q) { gl->deleteQueries(1, &q); q = 0; }
                for(auto& row : gl->stats) for(GLuint& q : row) if(q) { gl->deleteQueries(1, &q); q = 0; }
            }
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
            *statsReason = uint32_t(GfxReason::PIPELINE_STATISTICS);
            if(!host.glGetProcAddress) {
                *reason = uint32_t(GfxReason::NOT_IMPLEMENTED);
                return false;
            }
            gl = new Gl();
            load(gl->genQueries, host.glGetProcAddress, "glGenQueries");
            load(gl->deleteQueries, host.glGetProcAddress, "glDeleteQueries");
            load(gl->queryCounter, host.glGetProcAddress, "glQueryCounter");
            load(gl->getQueryObjectiv, host.glGetProcAddress, "glGetQueryObjectiv");
            load(gl->getQueryObjectui64v, host.glGetProcAddress, "glGetQueryObjectui64v");
            load(gl->beginQuery, host.glGetProcAddress, "glBeginQuery");
            load(gl->endQuery, host.glGetProcAddress, "glEndQuery");
            load(gl->getIntegerv, host.glGetProcAddress, "glGetIntegerv");
            load(gl->getStringi, host.glGetProcAddress, "glGetStringi");
            load(gl->flush, host.glGetProcAddress, "glFlush");
            load(gl->finish, host.glGetProcAddress, "glFinish");
            if(!gl->genQueries || !gl->deleteQueries || !gl->queryCounter || !gl->getQueryObjectiv || !gl->getQueryObjectui64v || !gl->getIntegerv || !gl->flush) {
                destroy();
                *reason = uint32_t(GfxReason::TIMESTAMP_QUERY);   // GL 3.3 코어의 ARB_timer_query 가 없음
                return false;
            }
            GLint major = 0, minor = 0;
            gl->getIntegerv(MAJOR_VERSION, &major);
            gl->getIntegerv(MINOR_VERSION, &minor);
            const bool core46 = major > 4 || (major == 4 && minor >= 6);
            if(gl->beginQuery && gl->endQuery && (core46 || (gl->getStringi && hasExtension("GL_ARB_pipeline_statistics_query")))) {
                gl->statsOk = true;
                *statsReason = 0;
            }
            const bool core43 = major > 4 || (major == 4 && minor >= 3);
            if(core43 || (gl->getStringi && hasExtension("GL_KHR_debug"))) {   // 디버그 이름(③b)
                load(gl->objectLabel, host.glGetProcAddress, "glObjectLabel");
                load(gl->pushDebugGroup, host.glGetProcAddress, "glPushDebugGroup");
                load(gl->popDebugGroup, host.glGetProcAddress, "glPopDebugGroup");
                if(!gl->objectLabel || !gl->pushDebugGroup || !gl->popDebugGroup) gl->objectLabel = nullptr;
            }
            *reason = 0;
            return true;
        }

        void reset(void*, uint32_t) {}   // GL 질의는 비우지 않고 다시 씀

        /// 칸을 마침(프레임 끝): 내보냄. 화면 표시(스왑)가 없는 앱(gputest)은 명령이 GPU 로 가지 않아 질의가 끝나지 않음 —
        /// GL_QUERY_RESULT_AVAILABLE 조회는 내보내지 않음.
        void slotDone(uint32_t) { gl->flush(); }

        void write(void*, uint32_t query, bool) {
            if(!gl->ts[query]) gl->genQueries(1, &gl->ts[query]);
            gl->queryCounter(gl->ts[query], TIMESTAMP);
        }

        void statsBegin(void*, uint32_t node, GpuProfileKind) {
            for(uint32_t k = 0; k < STAT_COUNT; ++k) {
                if(!gl->stats[node][k]) gl->genQueries(1, &gl->stats[node][k]);
                gl->beginQuery(STAT_TARGETS[k], gl->stats[node][k]);
            }
        }
        void statsEnd(void*, uint32_t, GpuProfileKind) {
            for(uint32_t k = 0; k < STAT_COUNT; ++k) gl->endQuery(STAT_TARGETS[k]);
        }

        bool ready(GLuint q, GLuint64* v) {
            if(!q) return false;
            GLint available = 0;
            gl->getQueryObjectiv(q, QUERY_RESULT_AVAILABLE, &available);
            if(!available) return false;
            gl->getQueryObjectui64v(q, QUERY_RESULT, v);
            return true;
        }

        bool readSpan(uint32_t begin, uint32_t end, float* ms) {
            GLuint64 a = 0, b = 0;
            if(!ready(gl->ts[begin], &a) || !ready(gl->ts[end], &b)) return false;
            *ms = float(double(b - a) / 1.0e6);   // GL_TIMESTAMP 는 ns
            return true;
        }

        bool readMs(uint32_t first, float* ms) { return readSpan(first, first + 1, ms); }

        /// 비교 판: glFinish(CPU 가 GPU 를 기다림). 없으면 아무것도 안 함.
        void drain(void*) { if(gl->finish) gl->finish(); }

        bool readStats(uint32_t node, uint64_t out[STAT_COUNT]) {
            GLuint64 v[STAT_COUNT];
            for(uint32_t k = 0; k < STAT_COUNT; ++k) if(!ready(gl->stats[node][k], &v[k])) return false;
            for(uint32_t k = 0; k < STAT_COUNT; ++k) out[k] = v[k];
            return true;
        }

        bool statsFor(GpuProfileKind) { return gl && gl->statsOk; }

        constexpr GLenum DEBUG_SOURCE_APPLICATION = 0x824A;
        void labelBegin(void*, const char* name) { if(gl->objectLabel) gl->pushDebugGroup(DEBUG_SOURCE_APPLICATION, 0, -1, name); }
        void labelEnd(void*) { if(gl->objectLabel) gl->popDebugGroup(); }

        /// handle 은 GL 이름. 종류 → KHR_debug 이름 공간(세트·가속 구조는 GL 객체가 없음).
        void objectName(GpuDebugObjectType type, uint64_t handle, const char* name) {
            if(!gl->objectLabel) return;
            GLenum ns = 0;
            switch(type) {
                case GpuDebugObjectType::TEXTURE: case GpuDebugObjectType::TEXTURE_VIEW: ns = 0x1702; break;   // GL_TEXTURE
                case GpuDebugObjectType::BUFFER: ns = 0x82E0; break;                                           // GL_BUFFER
                case GpuDebugObjectType::SAMPLER: ns = 0x82E6; break;                                          // GL_SAMPLER
                case GpuDebugObjectType::SHADER: ns = 0x82E1; break;                                           // GL_SHADER
                case GpuDebugObjectType::PIPELINE: case GpuDebugObjectType::COMPUTE_PIPELINE: ns = 0x82E2; break;   // GL_PROGRAM
                case GpuDebugObjectType::RENDERBUFFER: ns = 0x8D41; break;                                     // GL_RENDERBUFFER
                case GpuDebugObjectType::RENDER_PASS: case GpuDebugObjectType::FRAMEBUFFER: ns = 0x8D40; break;   // GL_FRAMEBUFFER
                default: return;
            }
            gl->objectLabel(ns, GLuint(handle), -1, name);
        }
        uint32_t namesReason() { return gl && gl->objectLabel ? 0u : uint32_t(GfxReason::GPU_DEBUG_NAMES); }
    }

    extern const Backend GL_BACKEND;
    const Backend GL_BACKEND = { "opengl3", create, destroy, reset, write, statsBegin, statsEnd, nullptr, slotDone, readMs, readStats, statsFor, false, 0,
                                 labelBegin, labelEnd, objectName, namesReason, drain, readSpan };
}
