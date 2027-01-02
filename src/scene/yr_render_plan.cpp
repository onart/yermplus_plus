// 패스 구성(spec-70 RP1). 형식과 규칙은 yr_render_plan.h 머리 주석.
#include "yr_render_plan.h"
#include "yr_data_pipeline.h"
#include "yr_lit.h"
#include "../core/yr_gfx.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_json.h"
#include "../core/yr_log.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace yr {
    namespace {
        // 화면 깊이(머리말 "깊이"): GLES·WebGL 의 화면 패스 깊이는 샘플링하지 않는 D24_UNORM_S8_UINT 만 됩니다(yr_gfx_gles_common.cpp).
#if defined(YR_USE_GLES3) || defined(YR_USE_WEBGL)
        constexpr TextureFormat SCREEN_DEPTH = TextureFormat::D24_UNORM_S8_UINT;
#else
        constexpr TextureFormat SCREEN_DEPTH = TextureFormat::D32_FLOAT;
#endif

        constexpr const char* LIT_FORWARD_NAME = "lit.forward";
        constexpr const char* LIT_FORWARD_TEXT =
            "{ \"plan\": 1, \"lit\": { \"output\": \"TONEMAPPED\" },\n"
            "  \"passes\": [ { \"name\": \"main\", \"draw\": [\"lit.depthPrepass\", \"lit.opaque\", \"lit.transparent\"],\n"
            "                \"write\": { \"color\": [\"screen\"], \"depth\": \"screen\" } } ],\n"
            "  \"unused\": [\"lit.shadow\"] }";

        /// 읽기 한 번. 첫 잘못의 이유와 자리를 기억합니다.
        class PlanReader {
        public:
            using Result = RenderPlanAsset::Result;
            Result error = Result::OK;
            String where;

            /// path 는 칸의 자리, key 는 그 안의 칸(nullptr 이면 path 자체).
            bool fail(Result r, const char* path, const char* key = nullptr) {
                error = r;
                where = path;
                if (key) {
                    if (!where.empty()) { where += '.'; }
                    where += key;
                }
                return false;
            }

            /// 객체이고 이 칸들만 가짐.
            template<size_t N> bool only(const Json& o, const char* path, const char* const (&keys)[N]) {
                if (!o.isObject()) { return fail(Result::BAD_VALUE, path); }
                for (size_t i = 0; i < o.size(); ++i) {
                    bool known = false;
                    for (size_t k = 0; k < N && !known; ++k) { known = std::strcmp(o.keyAt(i), keys[k]) == 0; }
                    if (!known) { return fail(Result::UNKNOWN_FIELD, path, o.keyAt(i)); }
                }
                return true;
            }

            /// 이름들의 배열(빈 글·겹침 거절)을 out 뒤에. other 에 있는 이름도 겹침입니다(nullptr 가능).
            bool names(const Json& v, const char* path, Array<String>* out, const Array<String>* other) {
                if (!v.isArray()) { return fail(Result::BAD_VALUE, path); }
                for (size_t i = 0; i < v.size(); ++i) {
                    char at[64];
                    std::snprintf(at, sizeof(at), "%s[%u]", path, unsigned(i));
                    size_t n = 0;
                    const char* s = v.at(i).isString() ? v.at(i).asString(&n) : nullptr;
                    if (n == 0 || std::strlen(s) != n) { return fail(Result::BAD_VALUE, at); }
                    for (const String& o : *out) { if (o == s) { return fail(Result::DUPLICATE, at); } }
                    if (other) { for (const String& o : *other) { if (o == s) { return fail(Result::DUPLICATE, at); } } }
                    out->pushBack(String(s));
                }
                return true;
            }
        };
    }

    // ================================================================ RenderPlanAsset

    const char* RenderPlanAsset::resultName(Result r) {
        switch (r) {
        case Result::OK: return "OK";
        case Result::JSON: return "JSON";
        case Result::VERSION: return "VERSION";
        case Result::UNKNOWN_FIELD: return "UNKNOWN_FIELD";
        case Result::MISSING: return "MISSING";
        case Result::BAD_VALUE: return "BAD_VALUE";
        case Result::DUPLICATE: return "DUPLICATE";
        case Result::SCREEN_ONLY: return "SCREEN_ONLY";
        }
        return "?";
    }

    RenderPlanAsset::Result RenderPlanAsset::parse(const char* text, size_t size, RenderPlanAsset* out, uint32_t* line, String* where) {
        *out = RenderPlanAsset();
        if (line) { *line = 0; }
        if (where) { *where = String(); }
        size_t errorAt = 0;
        const Json doc = Json::parse(text, size, true, &errorAt);
        if (doc.isDiscarded()) {
            if (line) {
                *line = 1;
                for (size_t i = 0; i < size && i < errorAt; ++i) { if (text[i] == '\n') { ++*line; } }
            }
            return Result::JSON;
        }

        PlanReader r;
        RenderPlanAsset a;
        auto read = [&]() -> bool {
            static const char* const ROOT[] = { "plan", "lit", "targets", "passes", "unused" };
            if (!doc.isObject()) { return r.fail(Result::BAD_VALUE, ""); }
            // 판을 먼저 봅니다: 새 판의 파일이 모르는 칸이 아니라 판 때문에 거절되게
            const Json* plan = doc.find("plan");
            if (!plan) { return r.fail(Result::MISSING, "plan"); }
            if (!plan->isInteger() || plan->asInt64() != int64_t(VERSION)) { return r.fail(Result::VERSION, "plan"); }
            if (!r.only(doc, "", ROOT)) { return false; }

            if (const Json* lit = doc.find("lit")) {
                static const char* const KEYS[] = { "output" };
                if (!r.only(*lit, "lit", KEYS)) { return false; }
                const Json* output = lit->find("output");
                if (!output) { return r.fail(Result::MISSING, "lit.output"); }
                const char* s = output->isString() ? output->asString() : "";
                if (std::strcmp(s, "HDR") == 0) { a.litOutput_ = LitOutput::HDR; }
                else if (std::strcmp(s, "TONEMAPPED") == 0) { a.litOutput_ = LitOutput::TONEMAPPED; }
                else { return r.fail(Result::BAD_VALUE, "lit.output"); }
                a.hasLit_ = true;
            }

            bool screenDepth = true;   // targets.screen.depth
            if (const Json* targets = doc.find("targets")) {
                if (!targets->isObject()) { return r.fail(Result::BAD_VALUE, "targets"); }
                for (size_t i = 0; i < targets->size(); ++i) {
                    if (std::strcmp(targets->keyAt(i), "screen") != 0) { return r.fail(Result::SCREEN_ONLY, "targets", targets->keyAt(i)); }
                }
                if (const Json* screen = targets->find("screen")) {
                    static const char* const KEYS[] = { "clear", "depth" };
                    if (!r.only(*screen, "targets.screen", KEYS)) { return false; }
                    if (const Json* c = screen->find("clear")) {
                        if (!c->isArray() || c->size() != 4) { return r.fail(Result::BAD_VALUE, "targets.screen.clear"); }
                        for (size_t i = 0; i < 4; ++i) {
                            a.clear_[i] = c->at(i).isNumber() ? c->at(i).asFloat() : NAN;
                            if (!std::isfinite(a.clear_[i])) { return r.fail(Result::BAD_VALUE, "targets.screen.clear"); }
                        }
                    }
                    if (const Json* d = screen->find("depth")) {
                        const char* s = d->isString() ? d->asString() : "";
                        if (std::strcmp(s, "NONE") == 0) { screenDepth = false; }
                        else if (std::strcmp(s, "AUTO") != 0) { return r.fail(Result::BAD_VALUE, "targets.screen.depth"); }
                    }
                }
            }

            const Json* passes = doc.find("passes");
            if (!passes) { return r.fail(Result::MISSING, "passes"); }
            if (!passes->isArray() || passes->empty()) { return r.fail(Result::BAD_VALUE, "passes"); }
            if (passes->size() > 1) { return r.fail(Result::SCREEN_ONLY, "passes[1]"); }
            const Json& pass = passes->at(0);
            static const char* const PASS[] = { "name", "draw", "write" };
            if (!r.only(pass, "passes[0]", PASS)) { return false; }
            const Json* name = pass.find("name");
            if (!name) { return r.fail(Result::MISSING, "passes[0].name"); }
            if (!name->isString() || name->asString()[0] == 0) { return r.fail(Result::BAD_VALUE, "passes[0].name"); }
            a.passName_ = name->asString();
            const Json* draw = pass.find("draw");
            if (!draw) { return r.fail(Result::MISSING, "passes[0].draw"); }
            if (!draw->isArray() || draw->empty()) { return r.fail(Result::BAD_VALUE, "passes[0].draw"); }
            if (!r.names(*draw, "passes[0].draw", &a.draws_, nullptr)) { return false; }

            const Json* write = pass.find("write");
            if (!write) { return r.fail(Result::MISSING, "passes[0].write"); }
            static const char* const WRITE[] = { "color", "depth" };
            if (!r.only(*write, "passes[0].write", WRITE)) { return false; }
            const Json* color = write->find("color");
            if (!color) { return r.fail(Result::MISSING, "passes[0].write.color"); }
            Array<String> colors;
            if (!r.names(*color, "passes[0].write.color", &colors, nullptr)) { return false; }
            if (colors.empty()) { return r.fail(Result::BAD_VALUE, "passes[0].write.color"); }
            if (colors.size() != 1 || !(colors[0] == "screen")) { return r.fail(Result::SCREEN_ONLY, "passes[0].write.color"); }
            if (const Json* d = write->find("depth")) {
                if (!d->isString()) { return r.fail(Result::BAD_VALUE, "passes[0].write.depth"); }
                if (std::strcmp(d->asString(), "screen") != 0) { return r.fail(Result::SCREEN_ONLY, "passes[0].write.depth"); }
                if (!screenDepth) { return r.fail(Result::BAD_VALUE, "passes[0].write.depth"); }   // 화면에 깊이가 없다고 적음
                a.hasDepth_ = true;
            }

            if (const Json* unused = doc.find("unused")) {
                if (!r.names(*unused, "unused", &a.unused_, &a.draws_)) { return false; }
            }
            return true;
        };
        if (!read()) {
            if (where) { *where = std::move(r.where); }
            return r.error;
        }
        *out = std::move(a);
        return Result::OK;
    }

    bool RenderPlanAsset::builtin(const char* name, RenderPlanAsset* out) {
        if (!name || std::strcmp(name, LIT_FORWARD_NAME) != 0) { return false; }
        return parse(LIT_FORWARD_TEXT, std::strlen(LIT_FORWARD_TEXT), out) == Result::OK;
    }

    bool AssetLoader<RenderPlanAsset>::decode(Array<uint8_t>&& bytes, Staged* out, uint32_t* detail) {
        uint32_t line = 0;
        String where;
        const RenderPlanAsset::Result r = RenderPlanAsset::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), out, &line, &where);
        *detail = uint32_t(r) | (line << 8);
        if (r == RenderPlanAsset::Result::OK) { return true; }
        LOGWARN("[plan]", RenderPlanAsset::resultName(r), "line", line, where);
        return false;
    }

    // ================================================================ RenderPlan

    RenderPlan* RenderPlan::first_ = nullptr;

    const char* RenderPlan::resultName(Result r) {
        switch (r) {
        case Result::OK: return "OK";
        case Result::EMPTY: return "EMPTY";
        case Result::LIT_MISMATCH: return "LIT_MISMATCH";
        case Result::UNKNOWN_PASS: return "UNKNOWN_PASS";
        case Result::SCREEN_BUSY: return "SCREEN_BUSY";
        case Result::VIEW: return "VIEW";
        }
        return "?";
    }

    RenderPlan::Result RenderPlan::build(const RenderPlanAsset& asset, View3D* view, PresentGraph* screen, int key, const LitPipeline* lit) {
        failedName_ = String();
        auto fail = [&](Result r) {
            LOGWARN("[plan]", resultName(r), asset.passName(), failedName_);
            return r;
        };

        // 1. 바꾸기 전에 볼 수 있는 것
        if (!asset.isLoaded() || !view || !screen) { return fail(Result::EMPTY); }
        if (asset.hasLit() && (!lit || !lit->isCreated() || lit->getOutput() != asset.litOutput())) { return fail(Result::LIT_MISMATCH); }
        ScenePass kinds[SCENE_PASS_MAX];
        uint32_t count = 0;
        for (const String& name : asset.draws()) {
            const ScenePass kind = ScenePass::find(name.cStr());
            if (!kind.isValid() || count == SCENE_PASS_MAX) {   // 이름마다 다른 종류라 등록된 것만이면 상한을 넘지 않음
                failedName_ = name.clone();
                return fail(Result::UNKNOWN_PASS);
            }
            kinds[count++] = kind;
        }
        const bool sameScreen = view_ && screen_ == screen;
        if (!sameScreen && screen->getRecorder()) { return fail(Result::SCREEN_BUSY); }
        if (!(sameScreen && key_ == key) && screen->getPredecessor(key)) { return fail(Result::SCREEN_BUSY); }

        // 2. 보기에 걸기. 같은 화면이면 옛것을 먼저 풀어야 하고, 거절되면 옛것을 도로 겁니다
        if (sameScreen) { view_->removeTarget(screen_); }
        if (!view->addTarget(screen, key, kinds, count)) {
            if (sameScreen) { view_->addTarget(screen_, key_, kinds_, kindCount_); }
            return fail(Result::VIEW);
        }
        if (view_ && !sameScreen) {
            view_->removeTarget(screen_);
            screen_->setPassOptions(RenderPassCreationOptions{});
        }

        // 3. 화면 패스(다음 프레임부터)
        RenderPassCreationOptions so;
        for (uint32_t i = 0; i < 4; ++i) { so.color[0].clear[i] = asset.clearColor()[i]; }
        so.depth.format = asset.hasDepth() ? SCREEN_DEPTH : TextureFormat::NONE;
        screen->setPassOptions(so);

        if (!view_) {
            next_ = first_;
            first_ = this;
        }
        view_ = view;
        screen_ = screen;
        key_ = key;
        for (uint32_t i = 0; i < count; ++i) { kinds_[i] = kinds[i]; }
        kindCount_ = count;
        unused_.clear();
        for (const String& name : asset.unused()) { unused_.pushBack(name.clone()); }
        publish(true);
        return Result::OK;
    }

    void RenderPlan::clear() {
        if (!view_) { return; }
        view_->removeTarget(screen_);
        screen_->setPassOptions(RenderPassCreationOptions{});
        for (RenderPlan** p = &first_; *p; p = &(*p)->next_) {
            if (*p == this) { *p = next_; break; }
        }
        next_ = nullptr;
        view_ = nullptr;
        screen_ = nullptr;
        kindCount_ = 0;
        unused_.clear();
        publish(false);
    }

    void RenderPlan::publish(bool check) {
        uint32_t drawn = 0;
        Array<String> unused;
        for (const RenderPlan* p = first_; p; p = p->next_) {
            for (uint32_t i = 0; i < p->kindCount_; ++i) { drawn |= 1u << p->kinds_[i].index(); }
            for (const String& name : p->unused_) { unused.pushBack(name.clone()); }
        }
        DataPipeline::setPlannedPasses(first_ != nullptr, drawn, std::move(unused), check);
    }
}
