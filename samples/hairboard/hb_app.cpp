#include "hb_app.h"
#include "hb_dye.h"
#include "hb_edit.h"
#include "hb_hat.h"
#include "hb_model.h"
#include "hb_shelf.h"
#include "hairboard_yrpack.h"

#include "../../src/core/yr_app.h"
#include "../../src/core/yr_asset_manager.h"
#include "../../src/core/yr_debug_param.h"
#include "../../src/core/yr_debug_param_enum.h"
#include "../../src/core/yr_gfx.h"
#include "../../src/core/yr_gfx_pass.h"
#include "../../src/core/yr_gpu_profile.h"
#include "../../src/core/yr_log.h"
#include "../../src/core/yr_string.h"
#include "../../src/core/yr_time.h"
#include "../../src/core/yr_unique_ptr.h"
#include "../../src/core/yr_update.h"
#include "../../src/core/yr_update_priority.h"
#include "../../src/font/yr_font_asset.h"
#include "../../src/physvis/yr_hair_groom.h"
#include "../../src/physvis/yr_hair_batch.h"
#include "../../src/physvis/yr_hair_lines.h"
#include "../../src/physvis/yr_hair_style_asset.h"
#include "../../src/platform/yr_file.h"
#include "../../src/platform/yr_gui.h"
#include "../../src/platform/yr_storage.h"
#include "../../src/scene/yr_pixel_art.h"
#include "../../src/ui/yr_ui_asset.h"
#include "../../src/ui/yr_ui_components.h"
#include "../../src/ui/yr_ui_debug_param.h"
#include "../../src/ui/yr_ui_draw_list.h"
#include "../../src/ui/yr_ui_drive.h"
#include "../../src/ui/yr_ui_input.h"
#include "../../src/ui/yr_ui_registry.h"
#include "../../src/ui/yr_ui_renderer.h"
#include "../../src/ui/yr_ui_root.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STB_IMAGE_WRITE_STATIC
#if defined(_MSC_VER)
#   pragma warning(push, 0)
#endif
#include <stb_image_write.h>
#if defined(_MSC_VER)
#   pragma warning(pop)
#endif

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace yr::hb {
    namespace {
        constexpr float DEG = 3.14159265358979f / 180.0f;
        constexpr float START_YAW = 0.5f, START_PITCH = 0.1f, START_DIST = 6.0f;
        constexpr float START_TARGET_Y = -0.45f;

        /// 머리 모양의 묶음 꼴(판과 --style). 고르면 묶음들을 그 꼴로 바꿈. CUSTOM 은 고친 것·불러온 것(--style 로는 못 고름).
        enum class HairStyle : uint32_t { DOWN, PONY, LOW, HALF_UP, TWIN, CUSTOM };
        const char* const STYLE_NAMES[] = { "down", "pony", "low", "halfup", "twin" };
        constexpr uint32_t STYLE_COUNT = 5;

        /// 앞머리 꼴(판과 --bangs). 고르면 앞머리와 가르마를 그 꼴로 바꿈. NONE 은 부위를 떼지 않고 나머지와 함께 기름.
        enum class BangsStyle : uint32_t { NONE, CURTAIN, FULL, SIDE, CUSTOM };
        const char* const BANGS_NAMES[] = { "none", "curtain", "full", "side" };
        constexpr uint32_t BANGS_COUNT = 4;

        /// 움직임 제한(판과 --limits). BODY = 목·어깨, HAND = 옆머리를 앞뒤로 쓸고 다니는 공.
        enum class Limits : uint32_t { NONE, HAT, BODY, HAT_BODY, HAND };
        const char* const LIMITS_NAMES[] = { "none", "hat", "body", "hatbody", "hand" };
        constexpr uint32_t LIMITS_COUNT = 5;

        /// 2D 모자(판과 --cover). PICTURE = 화면 그림의 알파로 앞뒤를 판정, MASK = 마스크 전용 그림으로. 켜면 3D 모자 제한은 빠짐.
        enum class Cover : uint32_t { NONE, PICTURE, MASK };
        const char* const COVER_NAMES[] = { "none", "picture", "mask" };
        constexpr uint32_t COVER_COUNT = 3;

        const char* const OUTLINE_NAMES[] = { "none", "shell", "screen" };
        constexpr uint32_t OUTLINE_COUNT = 3;

        // 화면 패스 깊이: GLES·WebGL 은 화면 버퍼가 정수 깊이라 D24_UNORM_S8_UINT, 나머지는 D32_FLOAT.
#if defined(YR_USE_GLES3) || defined(YR_USE_WEBGL)
        constexpr TextureFormat SCREEN_DEPTH = TextureFormat::D24_UNORM_S8_UINT;
#else
        constexpr TextureFormat SCREEN_DEPTH = TextureFormat::D32_FLOAT;
#endif

        /// 색을 정하는 셰이더(판과 --look). ENGINE = 엔진의 것(기본·카툰), DYE = 보드의 것(hb_dye.h), MIX = --crowd 의 머리마다 돌아가며 기본·카툰·보드.
        enum class Look : uint32_t { ENGINE, DYE, MIX };
        const char* const LOOK_NAMES[] = { "engine", "dye", "mix" };
        constexpr uint32_t LOOK_COUNT = 3;
        const char* const FORM_NAMES[] = { "strands", "clumps", "locks" };
        constexpr uint32_t FORM_COUNT = 3;
        /// 한 번에 고르는 스타일(--preset). 뒤쪽 넷은 가벼운 판.
        const char* const PRESET_NAMES[] = { "plain", "toon", "anime", "paint", "plain-light", "toon-light", "anime-light", "paint-light" };
        constexpr uint32_t PRESET_COUNT = 8;

        /// 머리를 움직이는 꼴(판과 --motion).
        enum class HeadMotion : uint32_t { STILL, TURN, NOD, TILT, WALK, JUMP };
        const char* const MOTION_NAMES[] = { "still", "turn", "nod", "tilt", "walk", "jump" };
        constexpr uint32_t MOTION_COUNT = 6;
        /// --shot 에서 한 프레임이 보내는 시간.
        constexpr float SHOT_TICK = 1.0f / 60.0f;

        struct Args {
            int width = 1280, height = 720;
            bool hidden = false;
            uint32_t frames = 0;   // 0 = 손으로 닫을 때까지
            uint32_t view = 0;
            float yaw = START_YAW, pitch = START_PITCH, dist = START_DIST;
            String shot;
            String load, save;     // --load·--save: 스타일 파일(.yrhair)을 시작할 때 읽음 · 기른 뒤 씀
            uint32_t motion = 0;
            uint32_t style = 0;
            uint32_t bangs = uint32_t(BangsStyle::CURTAIN);
            uint32_t limits = LIMITS_COUNT;   // LIMITS_COUNT = 안 고름(사람 모델이 있으면 몸, 없으면 없음)
            uint32_t cover = 0;
            bool toon = false;
            uint32_t outline = 0;
            uint32_t look = 0;
            uint32_t preset = 0;   // --preset: 꼴·카툰·외곽선을 한 번에(뒤에 오는 --form·--toon·--outline 이 이김)
            bool paint = false;    // --preset paint
            uint32_t form = 0;     // --form: 머리카락을 그리는 꼴(HairForm)
            bool model = true;     // --head model|plain: 사람 모델 · 타원체
            float limitsOn = 0.0f, limitsOff = 1.0e9f;   // --limits-on·--limits-off: 제한과 2D 모자를 이때부터·이때까지만(쓰고 벗기 확인)
            float move = 0.0f;     // --move: 이만큼(초) 움직인 뒤 머리를 처음 자리로 돌려 멈춤(0 = 계속)
            float tick = SHOT_TICK;   // --fps: --shot 이 한 프레임에 보내는 시간
            float uneven = 0.0f;      // --uneven: --shot 의 프레임 시간을 이 비율까지 흔듦(실제 프레임처럼). --clip 은 이어진 프레임을 찍음
            float at = 0.0f;       // --at: --shot 을 찍기 전에 보낼 시간(초)
            uint32_t clip = 1;     // --clip: 1/30 초마다 이어 찍을 장수
            bool drawSim = false;      // --draw-sim: 시뮬을 컴퓨트 대신 그리기로(HairBatch::setDrawSim)
            bool gpu = false;          // --gpu: GPU 측정을 켬(환경 변수 YR_GPU_PROFILE·COMPARE=1 과 같음 — 폰은 환경 변수를 못 줌)
            uint32_t crowd = 0;        // --crowd: 재기용 — 가운데 머리 대신 이만큼의 머리를 창 밖 타깃에
            uint32_t tile = 175;       // --tile: 머리 하나의 한 변(px)
            uint32_t drawEvery = 1;    // --draw-every: 머리마다 몇 프레임에 한 번 그리는가(머리끼리 고르게 나눔)
            uint32_t simEvery = 1;     // --sim-every: 머리마다 몇 프레임에 한 번 시간을 보내는가(모인 만큼 한꺼번에)
            bool together = false;     // --together: 한 타깃에 모두(콜 하나씩). 없으면 머리마다 타깃 하나
            bool panel = false;    // --panel: --shot 그림에 판도
            bool touch = false;    // --touch: 손가락으로 쓰는 판 배치(폰은 늘). 손가락은 --act finger·pinch 로
            bool resume = false;   // --resume: 지난번 마지막 작업을 이어서(인자가 하나도 없을 때도)
            Array<String> acts;    // --act: 시험용 — 저작 판과 손잡이의 조작을 차례로(doAct)
            String error;
        };
        Args gArgs;
        int gExit = 0;

        /// 조절 판이 바꾸는 값 전부.
        struct Settings {
            HairGrowOptions grow;
            HairShape shape;
            HairView view;
            HairMotion motion;
            float motionSize = 1.0f, motionSpeed = 1.0f;
            float simRate = 120.0f;
            float windSpeed = 0.0f, windYaw = 90.0f, gravity = 60.0f;
            StyleParts parts;
            bool ownHairline = false;      // parts.hairline 이 파일의 것(아니면 처음에 모델의 것으로)
            vec3 headRadii = HairGroom().headRadii;
            float tieRadius = HairTie().radius, tieSpread = HairTie().spread;   // 고른 묶음의 것
            float cutLength = 1.0f;        // 고른 다발의 길이(원래의 배)
            float plantRadius = HairPlant().radius, plantDensity = 1.0f, plantLength = 1.0f;   // 다음에 심을 다발
            float dyeFrom = 0.55f, dyeStreaks = 0.12f;
            float strandDensity = float(HairScatterOptions().strandDensity);
            float clumpDensity = float(HairScatterOptions().clumpDensity);
            float hatSize = 1.12f, hatUp = 0.03f, hatBrim = 0.15f, hatTilt = 12.0f, showBody = 0.0f;
            float seed = float(HairScatterOptions().seed);
            float pixel = 0.0f, pixelSamples = 4.0f, pixelLevels = 0.0f, pixelPalette = 0.0f, pixelStability = 0.5f;
            float lookYaw = 0.0f, lookPitch = 0.0f, lookRoll = 0.0f;
        };
        Settings gSettings;

        /// 스타일의 값을 설정에. 장면의 것(바람·중력·시뮬 빈도·보기)은 그대로 둠.
        void applyStyle(const HairStyleAsset& a) {
            Settings& s = gSettings;
            s.grow = a.grow;
            s.shape = a.shape;
            s.motion.drag = a.motion.drag; s.motion.hold = a.motion.hold; s.motion.bend = a.motion.bend;
            s.motion.follow = a.motion.follow; s.motion.inertia = a.motion.inertia;
            s.view.hairColor = a.view.hairColor; s.view.bandColor = a.view.bandColor;
            s.view.clumpTone = a.view.clumpTone; s.view.strandTone = a.view.strandTone;
            s.view.gloss = a.view.gloss; s.view.glossPower = a.view.glossPower;
            s.view.clumpRound = a.view.clumpRound; s.view.rootOrder = a.view.rootOrder;
            s.view.form = a.view.form; s.view.paint = a.view.paint;
            s.view.toon = a.view.toon; s.view.outlineColor = a.view.outlineColor;
            s.view.outlineWidth = a.view.outlineWidth; s.view.outlineDepth = a.view.outlineDepth;
            s.headRadii = a.groom.headRadii;
            s.parts.ties.clear();
            for (const HairTie& t : a.groom.ties) { s.parts.ties.pushBack(t); }
            if (!s.parts.ties.empty()) { s.tieRadius = s.parts.ties[0].radius; s.tieSpread = s.parts.ties[0].spread; }
            s.parts.bangs = a.groom.bangs;
            s.parts.part = a.groom.part;
            for (uint32_t i = 0; i < HairGroom::HAIRLINE_KNOTS; ++i) { s.parts.hairline[i] = a.groom.hairline[i]; }
            s.parts.cuts.clear();
            for (const HairCut& c : a.groom.cuts) { s.parts.cuts.pushBack(c); }
            s.parts.planted = a.groom.planted;
            s.parts.plants.clear();
            for (const HairPlant& p : a.groom.plants) { s.parts.plants.pushBack(p); }
            s.ownHairline = true;
            s.strandDensity = float(a.scatter.strandDensity); s.clumpDensity = float(a.scatter.clumpDensity); s.seed = float(a.scatter.seed);
        }

        /// 지금 설정의 스타일.
        void collectStyle(HairStyleAsset* a) {
            const Settings& s = gSettings;
            a->groom.headRadii = s.headRadii;
            for (uint32_t i = 0; i < HairGroom::HAIRLINE_KNOTS; ++i) { a->groom.hairline[i] = s.parts.hairline[i]; }
            a->groom.ties.clear();
            for (const HairTie& t : s.parts.ties) { a->groom.ties.pushBack(t); }
            a->groom.cuts.clear();
            for (const HairCut& c : s.parts.cuts) { a->groom.cuts.pushBack(c); }
            a->groom.planted = s.parts.planted;
            a->groom.plants.clear();
            for (const HairPlant& p : s.parts.plants) { a->groom.plants.pushBack(p); }
            a->groom.bangs = s.parts.bangs;
            a->groom.part = s.parts.part;
            a->grow = s.grow;
            a->scatter.strandDensity = uint32_t(s.strandDensity + 0.5f);
            a->scatter.clumpDensity = uint32_t(s.clumpDensity + 0.5f);
            a->scatter.seed = uint64_t(s.seed + 0.5f);
            a->shape = s.shape;
            a->motion = s.motion;
            a->view = s.view;
        }

        /// path 의 스타일을 설정에. 실패하면 아무것도 바꾸지 않고 까닭을 돌려줌(성공은 빈 글).
        String loadStyle(const char* path) {
            Array<uint8_t> bytes;
            if (!readFile(path, &bytes)) { return String("cannot read ") + path; }
            HairStyleAsset a;
            uint32_t line = 0;
            const HairStyleAsset::Result result = HairStyleAsset::parse(reinterpret_cast<const char*>(bytes.data()), bytes.size(), &a, &line);
            if (result != HairStyleAsset::Result::OK) {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "bad style: result %u line %u", unsigned(result), unsigned(line));
                return String(buf);
            }
            applyStyle(a);
            return String();
        }

        /// 묶음들을 고른 꼴로.
        void applyTies(HairStyle style) {
            Array<HairTie>& ties = gSettings.parts.ties;
            HairTie t;
            const vec4 notFront(0.0f, 0.0f, -1.0f, -0.62f);   // 앞머리는 안 묶음
            t.region[0] = notFront;
            switch (style) {
            case HairStyle::CUSTOM: return;
            case HairStyle::DOWN: ties.clear(); return;
            case HairStyle::PONY:
                t.position = vec3(0.0f, 0.55f, -1.12f);
                t.axis = vec3(0.0f, 0.35f, -1.0f);
                t.radius = 0.17f;
                break;
            case HairStyle::LOW:
                t.position = vec3(0.0f, -1.15f, -0.95f);
                t.axis = vec3(0.0f, -1.0f, -0.15f);
                t.radius = 0.17f;
                break;
            case HairStyle::HALF_UP:
                t.region[1] = vec4(0.0f, 1.0f, 0.0f, 0.38f);
                t.position = vec3(0.0f, 0.35f, -1.15f);
                t.axis = vec3(0.0f, -0.5f, -1.0f);
                t.radius = 0.12f;
                break;
            case HairStyle::TWIN:
                t.region[1] = vec4(1.0f, 0.0f, 0.0f, 0.0f);
                t.position = vec3(0.98f, 0.35f, -0.45f);
                t.axis = vec3(1.0f, 0.2f, -0.25f);
                t.radius = 0.14f;
                break;
            default: YR_DEBUG_ALERT("hairboard: 모르는 꼴", unsigned(style)); return;
            }
            ties.clear();
            ties.pushBack(t);
            if (style == HairStyle::TWIN) {
                ties.pushBack(t);
                StyleEditor::copyMirrored(&gSettings.parts, 0, 1);
            }
            gSettings.tieRadius = t.radius;
            gSettings.tieSpread = t.spread;
        }

        /// 앞머리와 가르마를 고른 꼴로.
        void applyBangs(BangsStyle style) {
            StyleParts& p = gSettings.parts;
            if (style == BangsStyle::CUSTOM) { return; }
            p.bangs = HairBangs();
            p.part = 0.0f;
            switch (style) {
            case BangsStyle::NONE: p.bangs.enabled = false; break;
            case BangsStyle::CURTAIN: break;
            case BangsStyle::FULL: p.bangs.sweep = 0.0f; p.bangs.length *= 0.75f; break;
            case BangsStyle::SIDE: p.bangs.sweep = 0.5f; p.part = 0.35f; break;
            case BangsStyle::CUSTOM: default: YR_DEBUG_ALERT("hairboard: 모르는 앞머리 꼴", unsigned(style)); return;
            }
        }

        /// 화면(sRGB) 색 ↔ 판의 색 칸(선형).
        vec4 toLinear(const vec3& c) {
            float v[3] = { c.x, c.y, c.z };
            for (float& f : v) { f = f <= 0.04045f ? f / 12.92f : std::pow((f + 0.055f) / 1.055f, 2.4f); }
            return vec4(v[0], v[1], v[2], 1.0f);
        }
        vec3 toScreen(const vec4& c) {
            float v[3] = { c.x, c.y, c.z };
            for (float& f : v) {
                f = f <= 0.0031308f ? f * 12.92f : 1.055f * std::pow(f, 1.0f / 2.4f) - 0.055f;
                f = f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
            }
            return vec3(v[0], v[1], v[2]);
        }

        /// 바뀌면 무엇을 다시 하는가.
        enum class Redo { NONE, SCATTER, GROW };

        /// 수 손잡이 하나: --set 의 키, 판의 경로, 범위, 간격(0 = 이어짐), 값.
        struct Knob {
            const char* key;
            const char* path;
            float low, high, step;
            float* value;
            Redo redo;
        };
        const Knob KNOBS[] = {
            { "clump", "뭉침/모음", 0.0f, 1.0f, 0.0f, &gSettings.shape.clump, Redo::NONE },
            { "clumpPower", "뭉침/모음 시작", 0.2f, 3.0f, 0.0f, &gSettings.shape.clumpPower, Redo::NONE },
            { "clumps", "뭉침/다발 수(온 구)", 20.0f, 800.0f, 10.0f, &gSettings.clumpDensity, Redo::SCATTER },
            { "splay", "뭉침/끝 벌어짐", 0.0f, 8.0f, 0.0f, &gSettings.shape.splay, Redo::NONE },
            { "clumpLength", "뭉침/다발 길이 차", 0.0f, 0.6f, 0.0f, &gSettings.shape.clumpLengthVary, Redo::NONE },
            { "strandLength", "뭉침/가닥 길이 차", 0.0f, 0.4f, 0.0f, &gSettings.shape.strandLengthVary, Redo::NONE },

            { "merge", "합침/세기", 0.0f, 1.0f, 0.0f, &gSettings.shape.merge, Redo::NONE },
            { "mergeLow", "합침/문턱 아래", 0.0f, 12.0f, 0.0f, &gSettings.shape.mergeLow, Redo::NONE },
            { "mergeHigh", "합침/문턱 위", 0.0f, 16.0f, 0.0f, &gSettings.shape.mergeHigh, Redo::NONE },
            { "mergeWidth", "합침/띠 굵기", 0.2f, 4.0f, 0.0f, &gSettings.shape.mergeWidth, Redo::NONE },
            { "round", "합침/입체감", 0.0f, 2.0f, 0.0f, &gSettings.view.clumpRound, Redo::NONE },

            { "strands", "가닥/가닥 수(온 구)", 500.0f, 40000.0f, 500.0f, &gSettings.strandDensity, Redo::SCATTER },
            { "width", "가닥/반폭", 0.001f, 0.03f, 0.0f, &gSettings.shape.strandWidth, Redo::NONE },
            { "seed", "가닥/씨앗", 0.0f, 50.0f, 1.0f, &gSettings.seed, Redo::SCATTER },
            { "order", "가닥/뿌리 고도 깊이", 0.0f, 0.4f, 0.0f, &gSettings.view.rootOrder, Redo::NONE },
            { "segmentPixels", "가닥/마디 사이 최대(픽셀)", 0.0f, 24.0f, 0.5f, &gSettings.view.segmentPixels, Redo::NONE },
            { "strandPixels", "가닥/합치는 폭(픽셀)", 0.0f, 8.0f, 0.1f, &gSettings.view.strandPixels, Redo::NONE },

            { "length", "머리 모양/길이", 0.3f, 5.0f, 0.0f, &gSettings.grow.length, Redo::GROW },
            { "frontLength", "머리 모양/이마 쪽 길이", 0.2f, 5.0f, 0.0f, &gSettings.grow.frontLength, Redo::GROW },
            { "gravity", "머리 모양/중력(음수 = 위로)", -8.0f, 12.0f, 0.0f, &gSettings.grow.gravity, Redo::GROW },
            { "lift", "머리 모양/뿌리 섬", 0.0f, 3.0f, 0.0f, &gSettings.grow.lift, Redo::GROW },
            { "cutLength", "머리 모양/고른 다발 길이(배)", HairCut::SHORTEST, HairCut::LONGEST, 0.0f, &gSettings.cutLength, Redo::NONE },
            { "volume", "머리 모양/부피", 0.0f, 0.5f, 0.0f, &gSettings.grow.volume, Redo::GROW },

            { "plantRadius", "심기/구역 크기", 0.04f, 0.6f, 0.0f, &gSettings.plantRadius, Redo::NONE },
            { "plantDensity", "심기/촘촘함(배)", 0.1f, 4.0f, 0.0f, &gSettings.plantDensity, Redo::NONE },
            { "plantLength", "심기/길이(배)", HairCut::SHORTEST, HairCut::LONGEST, 0.0f, &gSettings.plantLength, Redo::NONE },

            { "bangsLength", "앞머리/길이", 0.1f, 3.0f, 0.0f, &gSettings.parts.bangs.length, Redo::GROW },
            { "bangsClumps", "앞머리/다발 잘게(배)", 0.5f, 10.0f, 0.0f, &gSettings.parts.bangs.clumpDetail, Redo::GROW },
            { "bangsSweep", "앞머리/양옆으로 넘김", 0.0f, 1.0f, 0.0f, &gSettings.parts.bangs.sweep, Redo::GROW },
            { "bangsWidth", "앞머리/너비", 0.1f, 1.0f, 0.0f, &gSettings.parts.bangs.width, Redo::GROW },
            { "part", "앞머리/가르마 자리", -0.5f, 0.5f, 0.0f, &gSettings.parts.part, Redo::GROW },

            { "tieRadius", "묶음/고른 것의 굵기", 0.03f, 0.5f, 0.0f, &gSettings.tieRadius, Redo::GROW },
            { "tieSpread", "묶음/고른 것의 꼬리 퍼짐", 0.0f, 2.0f, 0.0f, &gSettings.tieSpread, Redo::GROW },

            { "motionSize", "머리 움직임/크기", 0.0f, 3.0f, 0.0f, &gSettings.motionSize, Redo::NONE },
            { "motionSpeed", "머리 움직임/빠르기", 0.1f, 4.0f, 0.0f, &gSettings.motionSpeed, Redo::NONE },
            { "wind", "바람/빠르기", 0.0f, 80.0f, 0.0f, &gSettings.windSpeed, Redo::NONE },
            { "windYaw", "바람/방향(0 = 뒤에서 앞)", -180.0f, 180.0f, 0.0f, &gSettings.windYaw, Redo::NONE },
            { "gust", "바람/흔들림", 0.0f, 2.0f, 0.0f, &gSettings.motion.gust, Redo::NONE },
            { "simGravity", "시뮬/중력", -100.0f, 200.0f, 0.0f, &gSettings.gravity, Redo::NONE },
            { "simRate", "시뮬/1 초의 단계 수", 15.0f, 240.0f, 5.0f, &gSettings.simRate, Redo::NONE },
            { "hold", "시뮬/정지 자세로 당김", 0.0f, 1500.0f, 0.0f, &gSettings.motion.hold, Redo::NONE },
            { "bend", "시뮬/뻣뻣함", 0.0f, 600.0f, 0.0f, &gSettings.motion.bend, Redo::NONE },
            { "drag", "시뮬/공기 끌림", 0.0f, 20.0f, 0.0f, &gSettings.motion.drag, Redo::NONE },
            { "follow", "시뮬/앞 점 되돌림", 0.0f, 1.0f, 0.0f, &gSettings.motion.follow, Redo::NONE },
            { "inertia", "시뮬/머리 관성", 0.0f, 1.0f, 0.0f, &gSettings.motion.inertia, Redo::NONE },

            { "hatSize", "제한/모자 크기(머리의 배)", 0.9f, 1.6f, 0.0f, &gSettings.hatSize, Redo::NONE },
            { "hatUp", "제한/모자 위로", -0.5f, 0.8f, 0.0f, &gSettings.hatUp, Redo::NONE },
            { "hatBrim", "제한/모자챙 높이", -0.9f, 0.9f, 0.0f, &gSettings.hatBrim, Redo::NONE },
            { "hatTilt", "제한/모자 뒤로 젖힘(도)", -40.0f, 60.0f, 0.0f, &gSettings.hatTilt, Redo::NONE },

            { "showBody", "제한/몸 도형도(0·1)", 0.0f, 1.0f, 1.0f, &gSettings.showBody, Redo::NONE },

            { "lookYaw", "머리 움직임/고개 좌우", -60.0f, 60.0f, 1.0f, &gSettings.lookYaw, Redo::NONE },
            { "lookPitch", "머리 움직임/고개 위아래", -30.0f, 30.0f, 1.0f, &gSettings.lookPitch, Redo::NONE },
            { "lookRoll", "머리 움직임/고개 갸웃", -45.0f, 45.0f, 1.0f, &gSettings.lookRoll, Redo::NONE },

            { "shadowEdge", "카툰/그늘 끝", 0.0f, 1.0f, 0.0f, &gSettings.view.toon.shadowEdge, Redo::NONE },
            { "lightEdge", "카툰/밝음 시작", 0.0f, 1.1f, 0.0f, &gSettings.view.toon.lightEdge, Redo::NONE },
            { "glossEdge", "카툰/반사 시작", 0.8f, 1.1f, 0.0f, &gSettings.view.toon.glossEdge, Redo::NONE },
            { "dyeFrom", "색/물드는 자리", 0.0f, 1.2f, 0.0f, &gSettings.dyeFrom, Redo::NONE },
            { "dyeStreaks", "색/브리지 비율", 0.0f, 1.0f, 0.0f, &gSettings.dyeStreaks, Redo::NONE },
            { "softness", "카툰/경계 부드러움", 0.0f, 0.3f, 0.0f, &gSettings.view.toon.softness, Redo::NONE },
            { "lineWidth", "카툰/선 굵기(픽셀)", 0.0f, 12.0f, 0.0f, &gSettings.view.outlineWidth, Redo::NONE },
            { "lineDepth", "카툰/선이 생기는 깊이 차", 0.0f, 0.5f, 0.0f, &gSettings.view.outlineDepth, Redo::NONE },
            { "bristle", "그림체/붓결", 0.0f, 2.0f, 0.0f, &gSettings.view.paint.bristle, Redo::NONE },
            { "paintVariety", "그림체/붓질마다 색 차", 0.0f, 2.0f, 0.0f, &gSettings.view.paint.variety, Redo::NONE },
            { "paintDry", "그림체/마른 끝", 0.0f, 2.0f, 0.0f, &gSettings.view.paint.dry, Redo::NONE },
            { "pixel", "픽셀아트/픽셀 크기(0 = 끔)", 0.0f, 16.0f, 1.0f, &gSettings.pixel, Redo::NONE },
            { "pixelSamples", "픽셀아트/표본(한 변)", 1.0f, 4.0f, 1.0f, &gSettings.pixelSamples, Redo::NONE },
            { "pixelLevels", "픽셀아트/색 단계(0 = 없음)", 0.0f, 32.0f, 1.0f, &gSettings.pixelLevels, Redo::NONE },
            { "pixelStability", "픽셀아트/깜빡임 줄이기", 0.0f, 1.0f, 0.0f, &gSettings.pixelStability, Redo::NONE },
            { "pixelPalette", "픽셀아트/팔레트(0·1)", 0.0f, 1.0f, 1.0f, &gSettings.pixelPalette, Redo::NONE },

            { "clumpTone", "색/다발 색 차", 0.0f, 1.0f, 0.0f, &gSettings.view.clumpTone, Redo::NONE },
            { "strandTone", "색/가닥 색 차", 0.0f, 1.0f, 0.0f, &gSettings.view.strandTone, Redo::NONE },
            { "gloss", "색/반사", 0.0f, 1.0f, 0.0f, &gSettings.view.gloss, Redo::NONE },
            { "ambient", "색/고른 빛", 0.0f, 1.0f, 0.0f, &gSettings.view.ambient, Redo::NONE },
        };

        const char* const P_VIEW = "보기/보기";
        const char* const P_HEAD = "보기/머리 바탕";
        const char* const P_STRANDS = "보기/가닥";
        const char* const P_BANDS = "보기/머리끈";
        const char* const P_STYLE = "묶음/꼴";
        const char* const P_BANGS = "앞머리/꼴";
        const char* const P_LIMITS = "제한/꼴";
        const char* const P_COVER = "제한/2D 모자";
        const char* const P_DRAW_LIMITS = "제한/도형 보기";
        const char* const P_HAIR_COLOR = "색/머리색";
        const char* const P_BAND_COLOR = "색/머리끈 색";
        const char* const P_LOOK = "색/셰이더";
        const char* const P_FORM = "가닥/그리는 꼴";
        const char* const P_PRESET = "스타일/고르기";
        const char* const P_PRESET_LIGHT = "스타일/가볍게";
        const char* const P_DYE_COLOR = "색/물들일 색";
        const char* const P_TOON = "카툰/음영";
        const char* const P_PAINT = "그림체/붓으로 칠하기";
        const char* const P_OUTLINE = "카툰/외곽선";
        const char* const P_TOON_COLORS[4] = { "카툰/그늘 색", "카툰/밝음 색", "카툰/반사 색", "카툰/선 색" };
        const char* const P_FILE = "파일/경로";
        const char* const P_SAVE = "파일/저장";
        const char* const P_LOAD = "파일/불러오기";
        const char* const P_FILE_RESULT = "파일/결과";
        const char* const P_RESET = "보기/처음 보기";
        const char* const P_SIM = "시뮬/움직임";
        const char* const P_SIM_RESET = "시뮬/정지 자세로";
        const char* const P_MOTION = "머리 움직임/꼴";
        const char* const P_INFO_COUNTS = "진단/기준·다발·가닥";
        const char* const P_INFO_FRAME = "진단/프레임";
        const char* const VALUE_LOCK = "측정 값(보기만)";

        class BoardApp final : public Updatee, public PassRecorder {
        public:
            BoardApp() : Updatee(Duration::zero(), PRIORITY_RENDER - 1) {
                Context::callOnTerminate([this] {
                    release();
                    delete this;
                });
            }

        private:
            /// --shot: 판 없이 헤어만.
            class ShotRecorder final : public PassRecorder {
            public:
                BoardApp* app = nullptr;
                void record(RenderPass& pass) override {
                    if (gArgs.panel) { app->recordAll(pass); }
                    else { app->drawScene(pass, gArgs.together ? 1 : 0); }
                }
            };

            /// 픽셀아트로 정리할 장면.
            class SceneRecorder final : public PassRecorder {
            public:
                BoardApp* app = nullptr;
                void record(RenderPass& pass) override { app->drawHead(pass, 0); }
            };

            /// --crowd 의 타깃 하나.
            class CrowdRecorder final : public PassRecorder {
            public:
                HairBatch* hair = nullptr;
                HairLines* lines = nullptr;
                uint32_t group = 0;
                void record(RenderPass& pass) override {
                    // 재기용이라 그림은 끼우지 않고 나눠 그리기만.
                    if (gArgs.cover == 0) {
                        hair->draw(pass, group);
                        if (lines && gSettings.view.outline == HairOutline::SCREEN) { lines->draw(pass, gSettings.view); }
                        return;
                    }
                    hair->draw(pass, group, HairSide::BEHIND);
                    hair->draw(pass, group, HairSide::FRONT);
                }
            };
            struct CrowdTarget {
                CrowdRecorder recorder;
                UniquePtr<PassGraph> node;
            };

            UniquePtr<AssetManager> assets;
            ui::Registry uiRegistry = ui::Registry::builtin();
            AssetRef<ui::Document> document;
            ui::Root root;
            ui::Input input;
            ui::Renderer renderer;
            ui::DrawList list, overlay;
            DebugParamView paramView;
            ui::Element* panel = nullptr;
            bool panelVisible = true;
            /// 손가락으로 쓰는 판(폰, --touch): 위의 단추 줄로 하나씩 폄. 머리는 판이 가리지 않는 자리(freeArea, 창의 비율)에 맞춤.
            enum class Tab : uint32_t { NONE, VALUES, FILES, EDIT };
            bool touchUi = false, tabsDirty = false, tall = false;
            Tab tab = Tab::EDIT;
            ui::Element* bar = nullptr;
            ui::Rect freeArea{ 0, 0, 1, 1 };
            /// 머리를 다루는 손가락 둘. 첫 손가락은 움직이거나 뗄 때까지 기다렸다가 왼쪽 버튼처럼 씀(그 전에 둘째가 닿으면 벌리기·옮기기).
            enum class Finger { NONE, WAIT, PRESS, TAP, PINCH, DONE };
            Finger finger = Finger::NONE;
            int64_t fingerIds[2] = { -1, -1 };
            vec2 fingerFrom, fingerLast[2];
            int64_t lastTouch = -1;                  // 지금까지 본 가장 뒤의 터치 번호
            bool wasBusy = false;                    // 앞 프레임에 누르고 있었는가(버튼·손가락)

            /// 저작 판(오른쪽)의 단추가 시킨 일. 이벤트 안에서 트리를 바꾸지 않게 모아 두었다가 updateMaker 에서.
            enum class Order { NONE, SAVE, FRESH, REMOVE, UNDO, REDO, OPEN, ADD_TIE, REMOVE_TIE, CAP, RESET_CLUMPS, BALD, REMOVE_CLUMPS, RIBBON, ROUND, HOME, RESET_COMB };
            ui::Element* maker = nullptr;            // 저작을 하지 않으면(재기) nullptr
            ui::TreeView* styleList = nullptr;
            ui::TextField* nameField = nullptr;
            ui::Element* statusText = nullptr;
            Order order = Order::NONE;
            Order asked = Order::NONE;               // 한 번 더 눌러야 하는 일
            StyleEditor editor;
            Array<vec4> clumpCurves;                 // 다발 모드에서 프레임마다 읽어 오는 곡선
            bool clumpsPending = false;
            inline static BoardApp* clumpReader = nullptr;   // 읽은 것을 받을 앱(닫히면 nullptr)
            float shownCut = 1.0f;                   // 판의 다발 길이가 따라간 값
            float dragPath = 0.0f;                   // 누른 뒤 커서가 움직인 길이(누르기와 끌기를 가름)
            StyleShelf shelf;
            String openName;                         // 지금 연 파일의 이름(없으면 빈 글)
            String savedText;                        // 마지막으로 저장한 글
            float modelLine[HairGroom::HAIRLINE_KNOTS] = {};
            /// 되돌리기: 스타일 글의 줄. 저장·불러오기와 같은 길이라 빠지는 칸이 없음.
            static constexpr size_t MAX_HISTORY = 200;
            Array<String> history;
            size_t historyAt = 0;
            size_t actAt = 0;
            uint32_t actStep = 0, actFrame = 0;
            vec2 actFrom, actBy;

            HeadModel model;
            PictureHat hat;
            Dye dye;
            Look hairLook = Look::ENGINE;
            vec4 dyePick = toLinear(vec3(0.20f, 0.62f, 0.78f));
            HairLines lines;
            PixelArt art;
            SceneRecorder sceneRecorder;
            uint32_t sceneWidth = 0, sceneHeight = 0;   // 머리를 그리는 타깃(픽셀아트면 그 원본)
            uint32_t hatCovers[2][PictureHat::SIDES] = {};   // 화면 그림의 알파, 마스크 전용
            Cover cover = Cover::NONE;
            bool modelReady = false;                  // 사람 모델을 읽었고 쓰기로 함
            vec3 bodyPosition;                        // 고개가 도는 자리(목) 밑
            vec3 headPosition;                        // 이번 프레임의 머리
            quat headRotation;
            float look[3] = {};                       // 판에서 정한 고개 가운데 지금까지 돌린 것
            HairGroom groom;
            HairScatterOptions scatter;               // groom 을 뿌린 값
            UniquePtr<HairBatch> hair;
            UniquePtr<PresentGraph> present;
            Redo redo = Redo::GROW;

            uint32_t groomStyle = HairBatch::NONE, head = HairBatch::NONE;   // hair 안의 번호
            Array<uint32_t> crowd;
            Array<UniquePtr<CrowdTarget>> crowdTargets;
            uint32_t crowdColumns = 1;

            ShotRecorder shotRecorder;
            UniquePtr<PassGraph> shotNode;
            CopyTarget shotCopy;
            bool shotDone = false;

            float yaw = START_YAW, pitch = START_PITCH, dist = START_DIST;
            vec3 target = vec3(0.0f, START_TARGET_Y, 0.0f);
            enum class Drag { NONE, ORBIT, PAN, HEAD, HANDLE, PLANT };
            Drag drag = Drag::NONE;
            vec2 lastCursor;

            HairStyle style = HairStyle::DOWN;
            BangsStyle bangs = BangsStyle::CURTAIN;
            vec4 toonPicks[4];
            HairLook preset = HairLook::PLAIN;      // 판의 스타일 칸. 바뀐 프레임에만 꼴·카툰·외곽선 칸에 옮겨 적음
            bool presetLight = false;
            vec4 hairPick, bandPick;                // 판의 색 칸에서 마지막으로 본 값
            String fileResult;
            HeadMotion headMotion = HeadMotion::STILL;
            Limits limits = Limits::NONE;
            float moved = 0.0f;                     // 지금까지 보낸 시간(초)
            float motionPhase = 0.0f;               // 움직임의 때(바퀴)
            HeadMotion playing = HeadMotion::STILL; // 지금 하는 움직임. 바꾸거나 멈출 때는 서서히 줄인 뒤에
            float motionEase = 0.0f;                // 움직임의 크기 0 ~ 1(시작·끝에 갑자기 돌지 않게)
            float dragYaw = 0.0f, dragPitch = 0.0f; // 가운데 끌기로 돌린 머리
            bool simulate = true;
            bool syncing = false;                     // 판이 아직 옛 값(syncPanel)
            TimePoint lastTime;
            enum class ShotState { WARM, COPY, READ, WAIT };
            ShotState shotState = ShotState::WARM;
            uint32_t shotIndex = 0;

            bool ready = false, failed = false;
            uint32_t frame = 0;
            uint32_t recordWidth = 0, recordHeight = 0;

            void fail(const char* what) {
                LOGERROR("[hairboard] failed:", what, "result", unsigned(Graphics::lastResult()), "reason", unsigned(Graphics::lastReason()));
                failed = true;
                gExit = 1;
                Window::getMainWindow().close();
            }

            void release() {
                clumpReader = nullptr;
                paramView.detach();
                if (present) { present->setRecorder(nullptr); }
                present.reset();
                shotNode.reset();
                crowdTargets.clear();
                if (art.source()) { art.source()->setPredecessor(0, nullptr); art.source()->setPredecessor(1, nullptr); }
                if (lines.node()) { lines.node()->setPredecessor(0, nullptr); }
                hair.reset();
            }

            bool setup() {
                if (!renderer.create()) { fail("ui renderer"); return false; }
                if (!attachAssetPack(hairboard_yrpack, hairboard_yrpack_size)) { fail("pack"); return false; }
#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
                const uint32_t threads = 0;
#else
                const uint32_t threads = 2;
#endif
                assets = makeUnique<AssetManager>(threads);
                assets->addLoader<Font>();
                assets->addLoader<ui::Atlas>();
                assets->addLoader<ui::StyleSheet>();
                assets->addLoader<ui::Document>();
                assets->addLoader<Blob>();
                {
                    AssetReceipt<ui::Document> slot;
                    assets->order<ui::Document>("hb/ui/main", &slot);
                    assets->wait(slot.order());
                    if (slot.status() != AssetReceipt<ui::Document>::Status::RECEIVED) { fail("ui document"); return false; }
                    document = slot.ref();
                    if (root.build(document, uiRegistry) != ui::Root::Result::OK) { fail("ui build"); return false; }
                    input.add(&root);
                    panel = root.find("panel");
                    ui::Element* box = root.find("debug");
                    if (!panel || !box) { fail("ui elements"); return false; }
                    if (!paramView.attach(box)) { fail("debug param view (YR_DEBUG_PARAM 0?)"); return false; }
                }
                if (!setupMaker()) { return false; }
                style = HairStyle(gArgs.style);
                bangs = BangsStyle(gArgs.bangs);
                if (!gArgs.acts.empty()) { ui::setDriveEnabled(true); }
                yaw = gArgs.yaw; pitch = gArgs.pitch; dist = gArgs.dist;
                lastCursor = Window::getMainWindow().cursorPos();

                RenderPassCreationOptions po;
                po.color[0].clear[0] = 0.20f; po.color[0].clear[1] = 0.21f; po.color[0].clear[2] = 0.25f; po.color[0].clear[3] = 1.0f;
                po.depth.format = SCREEN_DEPTH;
                po.sampleCount = 4;
                present = makeUnique<PresentGraph>(Window::getMainWindow());
                present->setDebugName("present");
                present->setPassOptions(po);
                present->setRecorder(this);
                if (!HairBatch::supported()) {
                    LOGWITH("[hairboard] backend", backendName(), "cannot run hair");
                    if (!gArgs.shot.empty()) { fail("shot without hair"); return false; }
                    return true;
                }
                if (gArgs.model) {
                    AssetReceipt<Blob> slot;
                    assets->order<Blob>("hb/model", &slot);
                    assets->wait(slot.order());
                    modelReady = slot.status() == AssetReceipt<Blob>::Status::RECEIVED && model.load(slot.ref()->bytes, gArgs.drawSim) && model.fit(&groom);
                    if (!modelReady) { fail("model"); return false; }
                    gSettings.view.scalpOnly = gArgs.crowd == 0;
                }
                for (uint32_t i = 0; i < HairGroom::HAIRLINE_KNOTS; ++i) {
                    modelLine[i] = groom.hairline[i];
                    if (!gSettings.ownHairline) { gSettings.parts.hairline[i] = groom.hairline[i]; }
                }
                if (gArgs.limits == LIMITS_COUNT) { gArgs.limits = uint32_t(modelReady && gArgs.crowd == 0 ? Limits::BODY : Limits::NONE); }
                hair = makeUnique<HairBatch>();
                hair->setDrawSim(gArgs.drawSim);
                if (!hair->create()) { fail("hair renderer"); return false; }
                if (!hat.create()) { fail("hat"); return false; }
                if (!dye.create()) { fail("dye"); return false; }
                if (!lines.create() || !art.create()) { fail("lines or pixel art"); return false; }
                sceneRecorder.app = this;
                for (uint32_t i = 0; i < 2; ++i) {
                    for (uint32_t side = 0; side < PictureHat::SIDES; ++side) { hatCovers[i][side] = hair->addCover(hat.cover(side, i == 1)); }
                }
                present->setPredecessor(0, hair.get());
                if (!gArgs.shot.empty()) {
                    po.width = uint32_t(gArgs.width);
                    po.height = uint32_t(gArgs.height);
                    po.color[0].format = TextureFormat::RGBA8_UNORM;
                    po.color[0].copySource = true;
                    RenderPass pass = Graphics::createRenderPass(po);
                    if (!pass) { fail("shot pass"); return false; }
                    shotCopy = Graphics::createColorCopyTarget(pass, 0, CopyTargetKind::BUFFER);
                    if (!shotCopy) { fail("shot copy target"); return false; }
                    shotRecorder.app = this;
                    shotNode = makeUnique<PassGraph>(pass, &shotRecorder);
                    shotNode->setDebugName("shot");
                    shotNode->setPredecessor(0, hair.get());
                    present->setPredecessor(1, shotNode.get());
                }
                if (gArgs.crowd > 0) {
                    const uint32_t drawn = (gArgs.crowd + gArgs.drawEvery - 1) / gArgs.drawEvery;
                    if (gArgs.together) { while (crowdColumns * crowdColumns < drawn) { ++crowdColumns; } }
                    for (uint32_t i = 0; i < (gArgs.together ? 1 : drawn); ++i) {
                        UniquePtr<CrowdTarget> t = makeUnique<CrowdTarget>();
                        RenderPassCreationOptions co = po;
                        co.width = co.height = gArgs.tile * crowdColumns;
                        co.color[0].format = TextureFormat::RGBA8_UNORM;
                        co.color[0].copySource = false;
                        RenderPass pass = Graphics::createRenderPass(co);
                        if (!pass) { fail("crowd pass"); return false; }
                        t->recorder.hair = hair.get();
                        if (gArgs.together) { t->recorder.lines = &lines; }
                        t->recorder.group = i + 1;
                        t->node = makeUnique<PassGraph>(pass, &t->recorder);
                        t->node->setDebugName("crowd_draw");
                        t->node->setPredecessor(0, hair.get());
                        present->setPredecessor(int(2 + i), t->node.get());
                        crowdTargets.pushBack(std::move(t));
                    }
                }
                return true;
            }

            /// 판 값을 읽음. 처음 등록의 기본값은 지금 값(--set 이 바꿔 둠).
            void readPanel() {
                gSettings.view.mode = HairViewMode(DebugParam::get<HairViewMode, UiDropdown>(P_VIEW, HairViewMode(gArgs.view), 1));
                gSettings.view.drawHead = DebugParam::get<bool, UiCheck>(P_HEAD, true, 2);
                gSettings.view.drawStrands = DebugParam::get<bool, UiCheck>(P_STRANDS, true, 3);
                gSettings.view.drawBands = DebugParam::get<bool, UiCheck>(P_BANDS, true, 4);
                const HairStyle nextStyle = DebugParam::get<HairStyle, UiDropdown>(P_STYLE, HairStyle(gArgs.style), 8);
                if (nextStyle != style) { style = nextStyle; applyTies(style); editor.tie = 0; redo = Redo::GROW; syncPanel(); }
                const BangsStyle nextBangs = DebugParam::get<BangsStyle, UiDropdown>(P_BANGS, BangsStyle(gArgs.bangs), 9);
                if (nextBangs != bangs) { bangs = nextBangs; applyBangs(bangs); redo = Redo::GROW; syncPanel(); }
                const bool wasSimulating = simulate;
                simulate = DebugParam::get<bool, UiCheck>(P_SIM, true, 5);
                if (DebugParam::popTrigger(P_SIM_RESET, 6) || wasSimulating != simulate) {
                    if (head != HairBatch::NONE) { hair->resetMotion(head); }
                }
                if (frame == 0) { hairPick = toLinear(gSettings.view.hairColor); bandPick = toLinear(gSettings.view.bandColor); }
                const vec4 hairNow = DebugParam::get<vec4, UiColor>(P_HAIR_COLOR, hairPick, 80);
                if (!(hairNow == hairPick)) { hairPick = hairNow; gSettings.view.hairColor = toScreen(hairNow); }
                const vec4 bandNow = DebugParam::get<vec4, UiColor>(P_BAND_COLOR, bandPick, 81);
                if (!(bandNow == bandPick)) { bandPick = bandNow; gSettings.view.bandColor = toScreen(bandNow); }
                {
                    const HairLook pick = DebugParam::get<HairLook, UiDropdown>(P_PRESET, HairLook(gArgs.preset % 4), 0);
                    const bool light = DebugParam::get<bool, UiCheck>(P_PRESET_LIGHT, gArgs.preset >= 4, 1);
                    if (frame == 0) { preset = pick; presetLight = light; }
                    if (pick != preset || light != presetLight) {
                        preset = pick;
                        presetLight = light;
                        HairView v;
                        v.setLook(pick, light);
                        DebugParam::request<HairForm>(P_FORM, v.form);
                        DebugParam::request<bool>(P_TOON, v.toon.enabled);
                        DebugParam::request<bool>(P_PAINT, v.paint.enabled);
                        if (v.paint.enabled) { DebugParam::request<float>("그림체/마른 끝", v.paint.dry); }
                        DebugParam::request<HairOutline>(P_OUTLINE, v.outline);
                    }
                }
                hairLook = DebugParam::get<Look, UiDropdown>(P_LOOK, Look(gArgs.look), 82);
                gSettings.view.form = DebugParam::get<HairForm, UiDropdown>(P_FORM, HairForm(gArgs.form), 8);
                dyePick = DebugParam::get<vec4, UiColor>(P_DYE_COLOR, dyePick, 83);
                gSettings.view.toon.enabled = DebugParam::get<bool, UiCheck>(P_TOON, gArgs.toon, 60);
                gSettings.view.paint.enabled = DebugParam::get<bool, UiCheck>(P_PAINT, gArgs.paint, 70);
                gSettings.view.outline = DebugParam::get<HairOutline, UiDropdown>(P_OUTLINE, HairOutline(gArgs.outline), 61);
                {
                    // 자동인 색은 보기 좋은 어림으로 띄워 두고, 손대면 그때부터 준 색.
                    HairView& v = gSettings.view;
                    vec3* const colors[4] = { &v.toon.shadow, &v.toon.light, &v.toon.gloss, &v.outlineColor };
                    for (uint32_t i = 0; i < 4; ++i) {
                        if (frame == 0) { toonPicks[i] = toLinear(colors[i]->x < 0.0f ? v.hairColor : *colors[i]); }
                        const vec4 now = DebugParam::get<vec4, UiColor>(P_TOON_COLORS[i], toonPicks[i], 62 + int(i));
                        if (!(now == toonPicks[i])) { toonPicks[i] = now; *colors[i] = toScreen(now); }
                    }
                }
                limits = DebugParam::get<Limits, UiDropdown>(P_LIMITS, Limits(gArgs.limits), 70);
                cover = DebugParam::get<Cover, UiDropdown>(P_COVER, Cover(gArgs.cover), 72);
                // 몸은 사람 모델이 있으면 그 모델이 보임. showBody 가 1 이면 맞춰 보려고 도형도.
                const bool shapes = DebugParam::get<bool, UiCheck>(P_DRAW_LIMITS, true, 71);
                const bool bodyShown = modelReady && gSettings.view.scalpOnly && gSettings.showBody < 0.5f;
                gSettings.view.drawLimits = !shapes ? 0u : !bodyShown ? ~0u : limits == Limits::BODY || (limits == Limits::HAT_BODY && cover != Cover::NONE) ? 0u : 1u;
                headMotion = DebugParam::get<HeadMotion, UiDropdown>(P_MOTION, HeadMotion(gArgs.motion), 7);
                int place = 10;
                for (const Knob& k : KNOBS) {
                    const float v = DebugParam::get<Ranged<float>, UiSlider>(k.path, { k.low, k.high, *k.value, k.step }, place++).val;
                    // 판의 값을 바꾸도록 부탁한 프레임에는 옛 값이 남아 있음.
                    if (v == *k.value || syncing) { continue; }
                    *k.value = v;
                    if (uint32_t(k.redo) > uint32_t(redo)) { redo = k.redo; }
                }
                syncing = false;
                // 지금 듣지 않는 손잡이는 까닭을 보이며 잠금.
                const bool own = gSettings.parts.bangs.enabled, tied = !gSettings.parts.ties.empty();
                for (const Knob& k : KNOBS) {
                    const float* const v = k.value;
                    const HairBangs& b = gSettings.parts.bangs;
                    const char* why = "";   // 까닭은 묶음마다 첫 줄에만
                    bool idle = false;
                    if (v == &gSettings.grow.frontLength) { idle = own; why = "이마 쪽은 앞머리가 덮음 — 앞머리/길이로"; }
                    else if (v == &b.length) { idle = !own; why = "앞머리 꼴이 없음(NONE)"; }
                    else if (v == &b.clumpDetail || v == &b.sweep || v == &b.width) { idle = !own; }
                    else if (v == &gSettings.tieRadius) { idle = !tied; why = "묶음이 없음"; }
                    else if (v == &gSettings.tieSpread) { idle = !tied; }
                    else if (v == &gSettings.cutLength) { idle = editor.pickedCount() == 0; why = "고른 다발이 없음 — 오른쪽 다발"; }
                    else if (v == &gSettings.clumpDensity || v == &gSettings.strandDensity) { idle = gSettings.parts.planted; why = "심은 머리에는 쓰지 않음 — 심기/촘촘함"; }
                    else if (v == &gSettings.plantRadius) { idle = !gSettings.parts.planted; why = "빈 두피에서 시작한 스타일에서만"; }
                    else if (v == &gSettings.plantDensity || v == &gSettings.plantLength) { idle = !gSettings.parts.planted; }
                    else { continue; }
                    if (idle) { DebugParam::lock(k.path, why); }
                    else { DebugParam::unlock(k.path); }
                }
                {
                    // 촘촘함 1 = 보통 머리(HairScatterOptions)만큼. 구역을 키우면 가닥도 넓이만큼 늚.
                    const float full = float(HairPlant().strands) * (gSettings.plantRadius * gSettings.plantRadius) / (HairPlant().radius * HairPlant().radius) * gSettings.plantDensity;
                    editor.brush.radius = gSettings.plantRadius;
                    editor.brush.strands = full < 1.0f ? 1 : full > float(HairPlant::MAX_STRANDS) ? HairPlant::MAX_STRANDS : uint32_t(full + 0.5f);
                    editor.brush.length = gSettings.plantLength;
                }
                if (editor.pickedCount() > 0 && gSettings.cutLength != shownCut) {
                    shownCut = gSettings.cutLength;
                    if (editor.setLength(&gSettings.parts, shownCut)) { redo = Redo::GROW; }
                }
                if (editor.tie < gSettings.parts.ties.size()) {
                    HairTie& t = gSettings.parts.ties[editor.tie];
                    if (t.radius != gSettings.tieRadius || t.spread != gSettings.tieSpread) {
                        t.radius = gSettings.tieRadius;
                        t.spread = gSettings.tieSpread;
                        const uint32_t partner = editor.mirror ? StyleEditor::partnerOf(gSettings.parts, editor.tie) : StyleEditor::NONE;
                        if (partner != StyleEditor::NONE) { StyleEditor::copyMirrored(&gSettings.parts, editor.tie, partner); }
                        redo = Redo::GROW;
                    }
                }
            }

            /// 설정이 판 밖에서 바뀐 뒤: 판의 손잡이도 그 값으로(다음 프레임에 반영).
            void syncPanel() {
                syncing = true;
                if (frame == 0) { return; }   // 아직 등록 전이라 처음 값으로 들어감
                DebugParam::request<HairForm>(P_FORM, gSettings.view.form);
                DebugParam::request<bool>(P_TOON, gSettings.view.toon.enabled);
                DebugParam::request<bool>(P_PAINT, gSettings.view.paint.enabled);
                for (const Knob& k : KNOBS) { DebugParam::request<Ranged<float>>(k.path, { k.low, k.high, *k.value, k.step }); }
                DebugParam::request<HairStyle>(P_STYLE, style);
                DebugParam::request<BangsStyle>(P_BANGS, bangs);
                DebugParam::request<vec4>(P_HAIR_COLOR, hairPick = toLinear(gSettings.view.hairColor));
                DebugParam::request<vec4>(P_BAND_COLOR, bandPick = toLinear(gSettings.view.bandColor));
                const HairView& v = gSettings.view;
                const vec3 colors[4] = { v.toon.shadow, v.toon.light, v.toon.gloss, v.outlineColor };
                for (uint32_t i = 0; i < 4; ++i) { DebugParam::request<vec4>(P_TOON_COLORS[i], toonPicks[i] = toLinear(colors[i].x < 0.0f ? v.hairColor : colors[i])); }
            }

            /// 고른 다발이나 그 길이가 바뀐 뒤.
            void followClump() {
                const float length = editor.pickedLength();
                gSettings.cutLength = shownCut = length > 0.0f ? length : 1.0f;
                syncPanel();
            }

            static void onClumps(const ReadbackResult& r, void* user) {
                BoardApp* const app = static_cast<BoardApp*>(user);
                if (app != clumpReader) { return; }   // 닫는 중에 온 것
                app->clumpsPending = false;
                if (r.result != GfxResult::OK) { return; }
                app->clumpCurves.resize(r.size / sizeof(vec4));
                std::memcpy(app->clumpCurves.data(), r.data, app->clumpCurves.size() * sizeof(vec4));
                app->editor.curves = app->clumpCurves.data();
                app->editor.curveClumps = uint32_t(app->clumpCurves.size() / (2 * HairBatch::CLUMP_POINTS));
            }

            /// 고른 묶음이 바뀌었거나 값이 끌려 바뀐 뒤.
            void followTie() {
                if (editor.tie >= gSettings.parts.ties.size()) { editor.tie = 0; }
                if (!gSettings.parts.ties.empty()) {
                    gSettings.tieRadius = gSettings.parts.ties[editor.tie].radius;
                    gSettings.tieSpread = gSettings.parts.ties[editor.tie].spread;
                }
                syncPanel();
            }

            /// 지금 스타일을 path 에.
            bool saveStyle(const char* path) {
                HairStyleAsset a;
                collectStyle(&a);
                const String text = a.write();
                const bool ok = writeFileAtomic(path, text.data(), text.size()) && flushStorage();
                fileResult = ok ? "저장함" : "저장하지 못함";
                LOGWITH("[hairboard] save", path, ok ? "ok" : "failed");
                return ok;
            }

            /// 불러오거나 되돌려 설정이 통째로 바뀐 뒤.
            void restyled() {
                style = HairStyle::CUSTOM;
                bangs = BangsStyle::CUSTOM;
                editor.release();
                editor.clearPicked();
                gSettings.cutLength = shownCut = 1.0f;
                if (maker && (editor.mode == EditMode::PLANT || editor.mode == EditMode::COMB) && !gSettings.parts.planted) { setMode(EditMode::NONE); }
                followTie();
                redo = Redo::GROW;
            }

            /// 판의 파일 묶음(저작 판이 없을 때).
            void updateFiles() {
                const String path = DebugParam::get<String, UiText>(P_FILE, gArgs.load.empty() ? storageFolder(StorageKind::DATA) + "style.yrhair" : String(gArgs.load.view()), 100);
                if (DebugParam::popTrigger(P_SAVE, 101)) { saveStyle(path.cStr()); }
                if (DebugParam::popTrigger(P_LOAD, 102)) {
                    String error = loadStyle(path.cStr());
                    LOGWITH("[hairboard] load", path.cStr(), error.empty() ? "ok" : error.cStr());
                    if (error.empty()) { restyled(); error = "불러옴"; }
                    fileResult = std::move(error);
                }
                showValue(P_FILE_RESULT, fileResult.cStr(), 103);
            }

            void bindOrder(const char* id, Order what) {
                ui::Element* const e = root.find(id);
                if (!e) { fail(id); return; }
                e->setEventHandler([this, what](ui::Element&, const ui::Event& event) {
                    if (event.type != ui::EventType::CLICK) { return false; }
                    order = what;
                    return true;
                });
            }
            void bindMode(const char* id, EditMode mode) {
                ui::Element* const e = root.find(id);
                if (!e) { fail(id); return; }
                e->setEventHandler([this, mode](ui::Element&, const ui::Event& event) {
                    if (event.type != ui::EventType::CLICK) { return false; }
                    setMode(editor.mode == mode ? EditMode::NONE : mode);
                    return true;
                });
            }

            void bindTab(const char* id, Tab what) {
                ui::Element* const e = root.find(id);
                if (!e) { fail(id); return; }
                e->setEventHandler([this, what](ui::Element&, const ui::Event& event) {
                    if (event.type != ui::EventType::CLICK) { return false; }
                    tab = tab == what ? Tab::NONE : what;
                    tabsDirty = true;
                    return true;
                });
            }

            /// 손가락으로 쓰는 판의 배치: 배율, 상태 표시줄과 키보드를 비킨 자리, 세로·가로에 따른 쌓기, 편 판 하나.
            void layoutTouch(Window& w, float width, float height) {
                // 짧은 변 400 픽셀마다 1 배, 0.25 단위(벡터 트레이스 앱과 같음).
                const float shorter = width < height ? width : height;
                float scale = std::floor(shorter / 400.0f * 4.0f) / 4.0f;
                scale = scale < 1.0f ? 1.0f : scale > 4.0f ? 4.0f : scale;
                if (scale != root.scale()) { root.setScale(scale); editor.scale = scale; }
                int x = 0, y = 0, sw = 0, sh = 0;
                w.getSafeArea(&x, &y, &sw, &sh);
                if (sw <= 0 || sh <= 0) { x = 0; y = 0; sw = int(width); sh = int(height); }
                int bottom = int(height) - w.getSoftKeyboardHeight();
                bottom = bottom < y + sh ? bottom : y + sh;
                const ui::Rect area{ float(x), float(y), float(sw), float(bottom > y ? bottom - y : 1) };
                root.setTarget(area);
                const bool nowTall = height > width;
                if (tabsDirty || nowTall != tall) {
                    tabsDirty = false;
                    tall = nowTall;
                    ui::Element* const files = root.find("maker-files");
                    ui::Element* const edit = root.find("maker-edit");
                    root.find("desk")->setProperty("layout", tall ? "column" : "row");
                    panel->setProperty("visible", tab == Tab::VALUES ? "true" : "false");
                    panel->setProperty("width", tall ? "fill" : "340");
                    panel->setProperty("height", tall ? "300" : "fill");
                    maker->setProperty("visible", tab == Tab::FILES || tab == Tab::EDIT ? "true" : "false");
                    maker->setProperty("width", tall ? "fill" : "280");
                    maker->setProperty("height", !tall ? "fill" : tab == Tab::FILES ? "300" : "fit");
                    files->setProperty("visible", tab == Tab::FILES ? "true" : "false");
                    edit->setProperty("visible", tab == Tab::EDIT ? "true" : "false");
                    root.find("hint")->setProperty("visible", tall ? "true" : "false");   // 가로 화면은 낮아서 자리가 없음
                    const struct { const char* id; Tab tab; } buttons[] = { { "tab-values", Tab::VALUES }, { "tab-files", Tab::FILES }, { "tab-edit", Tab::EDIT } };
                    for (const auto& b : buttons) {
                        ui::Element* const e = root.find(b.id);
                        if (b.tab == tab) { e->addClass("on"); }
                        else { e->removeClass("on"); }
                    }
                }
                root.update();
                // 값 판은 위(가로면 왼쪽), 저작 판은 아래(오른쪽).
                float left = area.x, top = area.y + bar->rect().height, right = area.x + area.width, end = area.y + area.height;
                if (tab == Tab::VALUES) { if (tall) { top += panel->rect().height; } else { left += panel->rect().width; } }
                else if (tab != Tab::NONE) { if (tall) { end -= maker->rect().height; } else { right -= maker->rect().width; } }
                if (right - left > 50.0f && end - top > 50.0f) { freeArea = ui::Rect{ left / width, top / height, (right - left) / width, (end - top) / height }; }
            }

            /// 머리를 화면에서 고칠 수 있는가. 손가락이면 판을 접고 넓게 써도 됨.
            bool editing() const { return maker && (touchUi || panelVisible); }

            void setMode(EditMode mode) {
                if (mode == EditMode::PLANT && !gSettings.parts.planted) { say("심기는 빈 두피에서 시작한 스타일에서만"); return; }
                if (mode == EditMode::COMB && !gSettings.parts.planted) { say("빗기는 빈 두피에서 시작한 스타일에서만"); return; }
                editor.release();
                editor.mode = mode;
                const struct { const char* id; EditMode mode; } buttons[] = { { "mode-ties", EditMode::TIES }, { "mode-part", EditMode::PART }, { "mode-line", EditMode::HAIRLINE }, { "mode-clumps", EditMode::CLUMPS }, { "mode-plant", EditMode::PLANT }, { "mode-comb", EditMode::COMB } };
                for (const auto& b : buttons) {
                    ui::Element* const e = root.find(b.id);
                    if (b.mode == mode) { e->addClass("on"); }
                    else { e->removeClass("on"); }
                }
                const char* hint = "";
                switch (mode) {
                case EditMode::NONE: break;
                case EditMode::TIES: hint = "파랑: 묶는 자리\n초록: 꼬리가 뻗는 쪽\n주황: 묶을 범위(가운데와 가장자리)"; break;
                case EditMode::PART: hint = "점을 옆으로 끌어 가르마를 옮김"; break;
                case EditMode::HAIRLINE: hint = "점을 위아래로 끌어 두피가 끝나는 선을 고침(좌우 같음)"; break;
                case EditMode::CLUMPS: hint = touchUi ? "머리카락을 눌러 다발을 고름\n파란 점을 끌어 길이를 고침" : "머리카락을 눌러 다발을 고름\n(Shift 로 여럿)\n파란 점을 끌어 길이를 고침"; break;
                case EditMode::PLANT: hint = touchUi ? "두피를 눌러 심고, 끌면 줄지어 심음\n(크기·길이는 값의 심기)\n두 손가락으로 돌려 보고 벌려서 키움" : "두피를 눌러 심고, 끌면 줄지어 심음\n(크기·길이는 왼쪽 판의 심기)\n머리 밖을 끌면 돌려 봄"; break;
                case EditMode::COMB: hint = touchUi ? "다발을 끌면 뿌리에서 그쪽으로 누움\n멀리 끌수록 멀리까지 가서 늘어짐\n뿌리(흰 점)에 놓으면 풀림" : "다발을 끌면 뿌리에서 그쪽으로 누움\n멀리 끌수록 멀리까지 가서 늘어짐\n(Shift 로 여럿, 흰 점에 놓으면 풀림)"; break;
                default: YR_DEBUG_ALERT("hairboard: 모르는 고치기 모드", unsigned(mode)); return;
                }
                root.find("hint")->setProperty("text", hint);
            }

            /// 저작 판. 머리 하나를 볼 때만.
            bool setupMaker() {
                maker = root.find("maker");
                if (!maker) { fail("maker panel"); return false; }
                const bool wanted = gArgs.crowd == 0 && HairBatch::supported();
#if defined(__ANDROID__)
                touchUi = wanted;
#else
                touchUi = wanted && gArgs.touch;
#endif
                if (!wanted) {
                    maker->setProperty("visible", "false");
                    maker = nullptr;
                    return true;
                }
                styleList = dynamic_cast<ui::TreeView*>(root.find("styles"));
                nameField = dynamic_cast<ui::TextField*>(root.find("style-name"));
                statusText = root.find("status");
                ui::Element* const mirror = root.find("mirror");
                if (!styleList || !nameField || !statusText || !mirror || !root.find("hint")) { fail("maker elements"); return false; }
                bindOrder("style-save", Order::SAVE);
                bindOrder("style-new", Order::FRESH);
                bindOrder("style-delete", Order::REMOVE);
                bindOrder("undo", Order::UNDO);
                bindOrder("redo", Order::REDO);
                bindOrder("tie-add", Order::ADD_TIE);
                bindOrder("tie-remove", Order::REMOVE_TIE);
                bindOrder("tie-cap", Order::CAP);
                bindMode("mode-ties", EditMode::TIES);
                bindMode("mode-part", EditMode::PART);
                bindMode("mode-line", EditMode::HAIRLINE);
                bindMode("mode-clumps", EditMode::CLUMPS);
                bindMode("mode-plant", EditMode::PLANT);
                bindMode("mode-comb", EditMode::COMB);
                bindOrder("comb-reset", Order::RESET_COMB);
                bindOrder("clump-reset", Order::RESET_CLUMPS);
                bindOrder("clump-remove", Order::REMOVE_CLUMPS);
                bindOrder("style-bald", Order::BALD);
                bindOrder("form-ribbon", Order::RIBBON);
                bindOrder("form-round", Order::ROUND);
                if (touchUi) {
                    bar = root.find("bar");
                    if (!bar) { fail("bar"); return false; }
                    bar->setProperty("visible", "true");
                    root.find("history")->setProperty("visible", "false");
                    bindOrder("bar-undo", Order::UNDO);
                    bindOrder("bar-redo", Order::REDO);
                    bindOrder("bar-home", Order::HOME);
                    bindTab("tab-values", Tab::VALUES);
                    bindTab("tab-files", Tab::FILES);
                    bindTab("tab-edit", Tab::EDIT);
                    Array<ui::Element*> all;
                    all.pushBack(bar);
                    all.pushBack(maker);
                    for (size_t i = 0; i < all.size(); ++i) {
                        ui::Element* const e = all[i];
                        if (e->hasClass("btn")) { e->addClass("touch"); }
                        for (size_t k = 0; k < e->childCount(); ++k) { all.pushBack(e->child(k)); }
                    }
                    tabsDirty = true;
                }
                if (failed) { return false; }
                styleList->setEventHandler([this](ui::Element&, const ui::Event& event) {
                    if (event.type != ui::EventType::CHANGE) { return false; }
                    order = Order::OPEN;
                    return true;
                });
                mirror->setEventHandler([this](ui::Element&, const ui::Event& event) {
                    if (event.type != ui::EventType::CHANGE) { return false; }
                    editor.mirror = event.value > 0.5f;
                    return true;
                });
                ui::Element* const many = root.find("many");
                if (!many) { fail("many"); return false; }
                many->setEventHandler([this](ui::Element&, const ui::Event& event) {
                    if (event.type != ui::EventType::CHANGE) { return false; }
                    pickMany = event.value > 0.5f;
                    return true;
                });
                if (gArgs.resume) {
                    Array<uint8_t> bytes;
                    if (readFile(resumePath().cStr(), &bytes)) {
                        const String error = loadStyle(resumePath().cStr());
                        if (error.empty()) { gArgs.style = uint32_t(HairStyle::CUSTOM); gArgs.bangs = uint32_t(BangsStyle::CUSTOM); gArgs.toon = gSettings.view.toon.enabled; gArgs.form = uint32_t(gSettings.view.form); gArgs.paint = gSettings.view.paint.enabled; say("지난번 작업을 이어서 엽니다"); }
                        else { LOGERROR("[hairboard] resume", error); }
                    }
                }
                listStyles();
                return true;
            }

            /// 저장하지 않고 닫아도 남는 마지막 작업.
            static String resumePath() { return storageFolder(StorageKind::DATA) + "last.yrhair"; }

            void say(const char* text) { statusText->setProperty("text", text); }

            void listStyles() {
                if (!shelf.refresh()) { say("스타일 폴더를 열지 못함"); }
                styleList->clear();
                for (const String& n : shelf.names()) {
                    const uint32_t item = styleList->addItem(ui::TreeView::NONE, n.view());
                    if (n.view() == openName.view()) { styleList->setSelected(item); }
                }
            }

            /// 지금 값이 되돌리기 줄의 끝과 다르면 이어 씀.
            void remember() {
                HairStyleAsset a;
                collectStyle(&a);
                String text = a.write();
                if (!history.empty() && history[historyAt].view() == text.view()) { return; }
                if (history.empty()) { savedText = text.clone(); }
                else {
                    while (history.size() > historyAt + 1) { history.popBack(); }
                    if (gArgs.resume && !writeFileAtomic(resumePath().cStr(), text.data(), text.size())) { LOGERROR("[hairboard] cannot keep last work"); }
                }
                if (history.size() == MAX_HISTORY) { history.erase(history.begin()); }
                history.pushBack(std::move(text));
                historyAt = history.size() - 1;
            }

            void recall(size_t at) {
                HairStyleAsset a;
                if (HairStyleAsset::parse(history[at].data(), history[at].size(), &a, nullptr) != HairStyleAsset::Result::OK) { YR_DEBUG_ALERT("hairboard: 되돌리기 글", at); return; }
                historyAt = at;
                applyStyle(a);
                restyled();
                if (gArgs.resume && !writeFileAtomic(resumePath().cStr(), history[at].data(), history[at].size())) { LOGERROR("[hairboard] cannot keep last work"); }
            }

            /// 새 묶음: 보고 있는 쪽의 머리를 모음. 앞의 묶음이 먼저 가져가지 않게 맨 앞에.
            void addTie() {
                StyleParts& p = gSettings.parts;
                vec3 d = headRotation.conjugate().rotate(gSettings.view.eye - headPosition).normal();
                if (d.z > 0.2f) { d = vec3(d.x, d.y > 0.5f ? d.y : 0.5f, -0.4f).normal(); }   // 앞에서 보고 있으면 뒤로
                const bool pair = editor.mirror && std::fabs(d.x) > 0.25f;
                if (editor.mirror && !pair) { d.x = 0.0f; d = d.normal(); }
                const uint32_t added = pair ? 2 : 1;
                if (p.ties.size() + added > HairGroom::MAX_TIES) { say("묶음은 여덟까지"); return; }
                HairTie t;
                t.region[0] = vec4(0.0f, 0.0f, -1.0f, -0.62f);
                t.region[1] = vec4(d, 0.5f);
                t.position = vec3(d.x * groom.headRadii.x, d.y * groom.headRadii.y, d.z * groom.headRadii.z) * (groom.headRatio(d) + 0.12f);
                t.axis = (d + vec3(0.0f, -0.4f, 0.0f)).normal();
                t.radius = 0.11f;
                Array<HairTie> ties;
                for (uint32_t i = 0; i < added; ++i) { ties.pushBack(t); }
                for (const HairTie& old : p.ties) { ties.pushBack(old); }
                p.ties = std::move(ties);
                if (pair) { StyleEditor::copyMirrored(&p, 0, 1); }
                editor.tie = 0;
                setMode(EditMode::TIES);
            }

            void removeTie() {
                StyleParts& p = gSettings.parts;
                if (editor.tie >= p.ties.size()) { say("뺄 묶음이 없음"); return; }
                const uint32_t partner = editor.mirror ? StyleEditor::partnerOf(p, editor.tie) : StyleEditor::NONE;
                Array<HairTie> ties;
                for (uint32_t i = 0; i < uint32_t(p.ties.size()); ++i) { if (i != editor.tie && i != partner) { ties.pushBack(p.ties[i]); } }
                p.ties = std::move(ties);
            }

            /// 고른 묶음을 머리 한쪽에서만(둥근 범위) ↔ 앞머리 말고 모두에서.
            void toggleCap() {
                StyleParts& p = gSettings.parts;
                if (editor.tie >= p.ties.size()) { say("묶음이 없음"); return; }
                HairTie& t = p.ties[editor.tie];
                const uint32_t partner = editor.mirror ? StyleEditor::partnerOf(p, editor.tie) : StyleEditor::NONE;
                if (vec3(t.region[1]).length() > 1e-6f) { t.region[1] = HairTie().region[1]; }
                else { t.region[1] = vec4(t.position.normal(), 0.3f); }
                if (partner != StyleEditor::NONE) { StyleEditor::copyMirrored(&p, editor.tie, partner); }
                setMode(EditMode::TIES);
            }

            /// 저작 판이 시킨 일과 단축키, 되돌리기 줄.
            void updateMaker(Window& w) {
                if (!maker) { return; }
                const bool control = w.isKeyDown(Key::LEFT_CONTROL) || w.isKeyDown(Key::RIGHT_CONTROL), shift = w.isKeyDown(Key::LEFT_SHIFT) || w.isKeyDown(Key::RIGHT_SHIFT);
                if (control && !typing()) {
                    if (w.isKeyDownNow(Key::Z)) { order = shift ? Order::REDO : Order::UNDO; }
                    if (w.isKeyDownNow(Key::Y)) { order = Order::REDO; }
                }
                if (control && w.isKeyDownNow(Key::S)) { order = Order::SAVE; }
                if (w.isKeyDownNow(Key::DEL) && !typing() && (editor.mode == EditMode::CLUMPS || editor.mode == EditMode::COMB)) { order = Order::REMOVE_CLUMPS; }
                const Order now = order;
                order = Order::NONE;
                if (now != Order::NONE) {
                    say("");
                    remember();   // 아직 줄에 안 든 값을 잃지 않게
                }
                const Order before = asked;
                if (now != Order::NONE) { asked = Order::NONE; }
                switch (now) {
                case Order::NONE: break;
                case Order::SAVE: {
                    const String name(nameField->text());
                    if (!StyleShelf::isName(name.view())) { say("이름을 적은 뒤 저장(\\ / : * ? 등은 못 씀)"); break; }
                    if (name.view() != openName.view() && shelf.has(name.view()) && before != Order::SAVE) { asked = Order::SAVE; say("같은 이름이 있음 — 한 번 더 누르면 덮어씀"); break; }
                    if (!saveStyle(shelf.pathOf(name.view()).cStr())) { say("저장하지 못함"); break; }
                    openName = name.clone();
                    savedText = history[historyAt].clone();
                    listStyles();
                    say("저장함");
                    break;
                }
                case Order::FRESH: case Order::BALD: {
                    HairStyleAsset a;
                    a.groom.headRadii = gSettings.headRadii;
                    for (uint32_t i = 0; i < HairGroom::HAIRLINE_KNOTS; ++i) { a.groom.hairline[i] = modelLine[i]; }
                    a.groom.planted = now == Order::BALD;
                    a.groom.bangs.enabled = now != Order::BALD;   // 앞머리 부위는 길이가 달라 심은 것이 자리에 따라 짧아짐
                    applyStyle(a);
                    openName = String();
                    nameField->setProperty("text", "");
                    styleList->setSelected(ui::TreeView::NONE);
                    restyled();
                    style = HairStyle::DOWN;
                    bangs = now == Order::BALD ? BangsStyle::NONE : BangsStyle::CURTAIN;
                    if (now == Order::BALD) { setMode(EditMode::PLANT); }
                    syncPanel();
                    remember();
                    savedText = history[historyAt].clone();
                    say("새 스타일(되돌리기로 앞의 것을 되살릴 수 있음)");
                    break;
                }
                case Order::OPEN: {
                    const uint32_t item = styleList->selected();
                    if (item >= shelf.names().size()) { break; }
                    const String name = shelf.names()[item].clone();
                    const String error = loadStyle(shelf.pathOf(name.view()).cStr());
                    if (!error.empty()) { LOGWITH("[hairboard] open", name, error); say("읽지 못하는 파일"); listStyles(); break; }
                    openName = name.clone();
                    nameField->setProperty("text", "");   // 같은 글이면 따르지 않으므로
                    nameField->setProperty("text", name.view());
                    restyled();
                    remember();
                    savedText = history[historyAt].clone();
                    say("열었음");
                    break;
                }
                case Order::REMOVE:
                    if (openName.empty()) { say("목록에서 지울 스타일을 먼저 여십시오"); break; }
                    if (before != Order::REMOVE) { asked = Order::REMOVE; say("한 번 더 누르면 파일을 지움"); break; }
                    if (!removeFile(shelf.pathOf(openName.view()).cStr())) { say("지우지 못함"); break; }
                    openName = String();
                    savedText = String();
                    listStyles();
                    say("파일을 지움. 화면의 머리는 그대로라 다시 저장할 수 있음");
                    break;
                case Order::UNDO: if (historyAt > 0) { recall(historyAt - 1); } else { say("더 되돌릴 것이 없음"); } break;
                case Order::REDO: if (historyAt + 1 < history.size()) { recall(historyAt + 1); } else { say("다시 할 것이 없음"); } break;
                case Order::HOME: resetView(); break;
                case Order::ADD_TIE: addTie(); tiesChanged(); break;
                case Order::REMOVE_TIE: removeTie(); tiesChanged(); break;
                case Order::CAP: toggleCap(); tiesChanged(); break;
                case Order::RESET_CLUMPS:
                    if (editor.pickedCount() == 0) { say("고른 다발이 없음"); break; }
                    if (editor.setLength(&gSettings.parts, 1.0f)) { redo = Redo::GROW; }
                    gSettings.cutLength = shownCut = 1.0f;
                    syncPanel();
                    break;
                case Order::RESET_COMB:
                    if (!gSettings.parts.planted) { say("빗기는 빈 두피에서 시작한 스타일에서만"); break; }
                    if (editor.pickedCount() == 0) { say("고른 다발이 없음"); break; }
                    if (editor.clearComb(&gSettings.parts)) { redo = Redo::GROW; }
                    break;
                case Order::RIBBON: case Order::ROUND: {
                    const HairPlant::Form form = now == Order::ROUND ? HairPlant::Form::ROUND : HairPlant::Form::RIBBON;
                    if (!gSettings.parts.planted) { say("단면은 빈 두피에서 시작한 스타일에서만"); break; }
                    // 고른 다발이 있으면 그것을, 없으면 다음에 심을 것을.
                    if ((editor.mode != EditMode::CLUMPS && editor.mode != EditMode::COMB) || editor.pickedCount() == 0) { editor.brush.form = form; }
                    else if (editor.setForm(&gSettings.parts, form)) { redo = Redo::GROW; }
                    break;
                }
                case Order::REMOVE_CLUMPS:
                    if (!gSettings.parts.planted) { say("지우기는 빈 두피에서 시작한 스타일에서만"); break; }
                    if (editor.pickedCount() == 0) { say("고른 다발이 없음"); break; }
                    if (editor.removePicked(&gSettings.parts) > 0) { redo = Redo::GROW; }
                    followClump();
                    break;
                default: YR_DEBUG_ALERT("hairboard: 모르는 일", unsigned(now)); return;
                }
                {
                    const int32_t form = gSettings.parts.planted ? int32_t(editor.shownForm()) : -1;
                    if (form != shownForm) {
                        shownForm = form;
                        const char* const ids[2] = { "form-ribbon", "form-round" };
                        for (int32_t i = 0; i < 2; ++i) {
                            if (i == form) { root.find(ids[i])->addClass("on"); }
                            else { root.find(ids[i])->removeClass("on"); }
                        }
                    }
                }
                // 끄는 동안은 모으고, 손을 떼면 한 번에.
                bool busy = w.isKeyDown(MouseButton::LEFT);
                for (const Touch& t : w.touches()) { busy = busy || t.isPressed(); }
                if (!busy && (frame % 10 == 0 || wasBusy || w.isKeyUpNow(MouseButton::LEFT))) { remember(); }
                wasBusy = busy;
                if (!history.empty()) {
                    const bool unsaved = history[historyAt].view() != savedText.view();
                    if (unsaved != shownUnsaved) {
                        shownUnsaved = unsaved;
                        root.find("style-save")->setProperty("text", unsaved ? "저장 *" : "저장");
                    }
                }
            }
            bool shownUnsaved = false;
            int32_t shownForm = -1;                  // 판에 켜 보인 단면(심은 스타일이 아니면 -1)

            void tiesChanged() {
                style = HairStyle::CUSTOM;
                followTie();
                redo = Redo::GROW;
            }

            bool typing() const { return dynamic_cast<const ui::TextField*>(root.focus()) != nullptr; }

            /// 손잡이를 끌어 값이 바뀐 뒤.
            void dragged() {
                if (editor.mode == EditMode::TIES) { style = HairStyle::CUSTOM; }
                if (editor.mode == EditMode::PART) { bangs = BangsStyle::CUSTOM; }
                syncPanel();
                redo = Redo::GROW;
            }

            /// --act 하나씩: 단추는 UI 조작으로, 끌기는 창에 넣은 마우스로 — 손으로 하는 것과 같은 길.
            void doAct(Window& w) {
                if (actAt >= gArgs.acts.size() || frame < 4 || frame < actFrame) { return; }
                const String& act = gArgs.acts[actAt];
                char name[64] = {};
                float x = 0.0f, y = 0.0f;
                InputEvent e;
                // head:x,y — 창 가운데에서 가운데 버튼으로 끌어 고개를 돌림. 나머지는 pull 과 같음.
                const bool turning = std::sscanf(act.cStr(), "head:%f,%f", &x, &y) == 2;
                if (turning || std::sscanf(act.cStr(), "pull:%63[a-z0-9],%f,%f", name, &x, &y) == 3) {
                    if (turning) { e.button = MouseButton::MIDDLE; }
                    e.kind = InputEvent::Kind::CURSOR;
                    switch (actStep++) {
                    case 0:
                        if (turning) { actFrom = vec2(float(gArgs.width) * 0.5f, float(gArgs.height) * 0.5f); }
                        else if (!editor.find(name, gSettings.parts, &actFrom)) { LOGERROR("[hairboard] act: no handle", name); fail("act"); return; }
                        actBy = vec2(x, y);
                        e.pos = actFrom;
                        break;
                    case 1: e.kind = InputEvent::Kind::MOUSE_DOWN; break;
                    case 2: case 3: case 4: case 5: e.pos = actFrom + actBy * (float(actStep - 2) * 0.25f); break;
                    default: e.kind = InputEvent::Kind::MOUSE_UP; actStep = 0; ++actAt; actFrame = frame + 4; break;
                    }
                    w.injectInput(e);
                    return;
                }
                // set:키=값(--set 과 같은 키), wait:프레임.
                unsigned frames = 0;
                if (std::sscanf(act.cStr(), "wait:%u", &frames) == 1) { ++actAt; actFrame = frame + frames; return; }
                if (std::sscanf(act.cStr(), "set:%63[A-Za-z0-9]=%f", name, &x) == 2) {
                    for (const Knob& k : KNOBS) {
                        if (std::strcmp(k.key, name) != 0) { continue; }
                        *k.value = x < k.low ? k.low : x > k.high ? k.high : x;
                        if (uint32_t(k.redo) > uint32_t(redo)) { redo = k.redo; }
                        syncPanel();
                        ++actAt;
                        actFrame = frame + 2;
                        return;
                    }
                }
                // add:x,y — Shift 를 누른 채 tap.
                if (std::sscanf(act.cStr(), "add:%f,%f", &x, &y) == 2) {
                    const InputEvent::Kind kinds[5] = { InputEvent::Kind::KEY_DOWN, InputEvent::Kind::CURSOR, InputEvent::Kind::MOUSE_DOWN, InputEvent::Kind::MOUSE_UP, InputEvent::Kind::KEY_UP };
                    e.kind = kinds[actStep];
                    e.key = Key::LEFT_SHIFT;
                    e.pos = vec2(x, y);
                    w.injectInput(e);
                    if (++actStep == 5) { actStep = 0; ++actAt; actFrame = frame + 4; }
                    return;
                }
                // stroke:x,y,dx,dy — 그 자리에서 왼쪽 버튼으로 끎.
                if (std::sscanf(act.cStr(), "stroke:%f,%f,%f,%f", &x, &y, &actBy.x, &actBy.y) == 4) {
                    constexpr uint32_t MOVES = 24;
                    const float t = actStep < 2 ? 0.0f : float(actStep - 1) / float(MOVES);
                    e.kind = actStep == 1 ? InputEvent::Kind::MOUSE_DOWN : actStep == MOVES + 2 ? InputEvent::Kind::MOUSE_UP : InputEvent::Kind::CURSOR;
                    e.pos = vec2(x, y) + actBy * (t > 1.0f ? 1.0f : t);
                    w.injectInput(e);
                    if (++actStep == MOVES + 3) { actStep = 0; ++actAt; actFrame = frame + 4; }
                    return;
                }
                // finger:x,y,dx,dy — 한 손가락으로 끎(0,0 이면 톡). pinch:x,y,d0,d1 — (x, y) 양옆의 두 손가락 사이를 d0 에서 d1 로.
                const bool pinch = std::sscanf(act.cStr(), "pinch:%f,%f,%f,%f", &x, &y, &actBy.x, &actBy.y) == 4;
                if (pinch || std::sscanf(act.cStr(), "finger:%f,%f,%f,%f", &x, &y, &actBy.x, &actBy.y) == 4) {
                    constexpr uint32_t MOVES = 24;
                    const float t = float(actStep > MOVES ? MOVES : actStep) / float(MOVES);
                    e.kind = actStep == 0 ? InputEvent::Kind::TOUCH_DOWN : actStep > MOVES ? InputEvent::Kind::TOUCH_UP : InputEvent::Kind::TOUCH_MOVE;
                    for (int i = 0; i < (pinch ? 2 : 1); ++i) {
                        e.touchId = i;
                        e.pos = pinch ? vec2(x + (i ? 0.5f : -0.5f) * (actBy.x + (actBy.y - actBy.x) * t), y) : vec2(x, y) + actBy * t;
                        w.injectInput(e);
                    }
                    if (++actStep == MOVES + 2) { actStep = 0; ++actAt; actFrame = frame + 6; }
                    return;
                }
                // tap:x,y — 창의 그 자리를 왼쪽 버튼으로 한 번.
                if (std::sscanf(act.cStr(), "tap:%f,%f", &x, &y) == 2) {
                    e.kind = actStep == 0 ? InputEvent::Kind::CURSOR : actStep == 1 ? InputEvent::Kind::MOUSE_DOWN : InputEvent::Kind::MOUSE_UP;
                    e.pos = vec2(x, y);
                    w.injectInput(e);
                    if (++actStep == 3) { actStep = 0; ++actAt; actFrame = frame + 4; }
                    return;
                }
                // ctrl:Z — Ctrl 을 누른 채 글쇠 하나.
                if (std::strncmp(act.cStr(), "ctrl:", 5) == 0 && act.size() == 6 && act.cStr()[5] >= 'A' && act.cStr()[5] <= 'Z') {
                    const Key key = Key(uint32_t(Key::A) + uint32_t(act.cStr()[5] - 'A'));
                    e.kind = actStep < 2 ? InputEvent::Kind::KEY_DOWN : InputEvent::Kind::KEY_UP;
                    e.key = actStep == 0 || actStep == 3 ? Key::LEFT_CONTROL : key;
                    w.injectInput(e);
                    if (++actStep == 4) { actStep = 0; ++actAt; actFrame = frame + 4; }
                    return;
                }
                ui::DriveResult result = ui::DriveResult::NOT_FOUND;
                if (std::sscanf(act.cStr(), "click:%63s", name) == 1) { result = input.drive(StringView(name), ui::DriveCommand::press()); }
                else if (std::strncmp(act.cStr(), "name:", 5) == 0) { result = input.drive("style-name", ui::DriveCommand::setText(StringView(act.cStr() + 5))); }
                else if (std::strncmp(act.cStr(), "open:", 5) == 0) { result = input.drive("styles", ui::DriveCommand::select(uint32_t(std::strtoul(act.cStr() + 5, nullptr, 10)))); }
                if (result != ui::DriveResult::OK) { LOGERROR("[hairboard] act failed:", act, unsigned(result)); fail("act"); return; }
                ++actAt;
                actFrame = frame + 4;
            }

            void refresh() {
                if (!hair) { return; }
                if (redo != Redo::NONE) {
                    const TimePoint t0 = TimePoint::now();
                    HairStyleAsset a;
                    collectStyle(&a);
                    scatter = a.scatter;
                    groom.headRadii = a.groom.headRadii;
                    groom.ties = std::move(a.groom.ties);
                    groom.bangs = a.groom.bangs;
                    groom.part = a.groom.part;
                    groom.cuts = std::move(a.groom.cuts);
                    groom.planted = a.groom.planted;
                    groom.plants = std::move(a.groom.plants);
                    for (uint32_t i = 0; i < HairGroom::HAIRLINE_KNOTS; ++i) { groom.hairline[i] = a.groom.hairline[i]; }
                    const bool ok = (redo != Redo::GROW || groom.grow(gSettings.grow)) && (groom.planted ? groom.plant(scatter.seed) : groom.scatter(scatter));
                    redo = Redo::NONE;
                    if (!ok) { fail("groom"); return; }
                    // 머릿속에 놓여 올려진 묶음은 손잡이와 저장도 그 자리로.
                    for (uint32_t i = 0; i < uint32_t(groom.ties.size()); ++i) { gSettings.parts.ties[i].position = groom.ties[i].position; }
                    if (groomStyle != HairBatch::NONE) {
                        if (!hair->setStyle(groomStyle, groom)) { fail("style"); return; }
                    }
                    else {
                        groomStyle = hair->addStyle(groom);
                        if (groomStyle == HairBatch::NONE) { fail("style"); return; }
                        hair->reserveHeads(gArgs.crowd);
                        if (gArgs.crowd == 0) { head = hair->addHead(groomStyle); }
                        for (uint32_t i = 0; i < gArgs.crowd; ++i) { crowd.pushBack(hair->addHead(groomStyle)); }
                    }
                    LOGWITH("[hairboard] groom guides", groom.guides().size(), "clumps", groom.clumps().size(), "strands", groom.strands().size(),
                            "ms", double((TimePoint::now() - t0).nanoseconds()) / 1e6);
                    if (editor.mode == EditMode::CLUMPS && editor.dragging()) { followClump(); }
                }
                sceneWidth = recordWidth && !shotNode ? recordWidth : uint32_t(gArgs.width);
                sceneHeight = recordHeight && !shotNode ? recordHeight : uint32_t(gArgs.height);
                const bool pixels = gSettings.pixel >= 1.0f && crowd.empty();
                if (pixels) {
                    const uint32_t size = uint32_t(gSettings.pixel), samples = uint32_t(gSettings.pixelSamples);
                    const uint32_t w = sceneWidth / size, h = sceneHeight / size;
                    if (!art.resize(w ? w : 1, h ? h : 1, samples, &sceneRecorder, vec4(0.20f, 0.21f, 0.25f, 1.0f))) { fail("pixel art"); return; }
                    sceneWidth = (w ? w : 1) * samples;
                    sceneHeight = (h ? h : 1) * samples;
                    art.setLevels(gSettings.pixelLevels < 2.0f ? 0 : uint32_t(gSettings.pixelLevels));
                    setPalette();
                    art.setStability(gSettings.pixelStability);
                    art.advance();
                    art.source()->setPredecessor(0, hair.get());
                }
                const bool screenLines = gSettings.view.outline == HairOutline::SCREEN;
                if (screenLines) {
                    const uint32_t side = gArgs.tile * crowdColumns;
                    if (!lines.resize(hair.get(), crowd.empty() ? sceneWidth : side, crowd.empty() ? sceneHeight : side, crowd.empty() ? 0 : 1)) { fail("lines"); return; }
                }
                // 선은 장면을 그리는 노드 앞에, 픽셀아트는 화면 앞에.
                PassGraph* const lineNode = screenLines ? lines.node() : nullptr;
                PassGraph* const shown = shotNode ? shotNode.get() : nullptr;
                if (art.source()) { art.source()->setPredecessor(1, lineNode); }
                present->setPredecessor(5001, lineNode);
                present->setPredecessor(5002, pixels ? art.node() : nullptr);
                if (shown) { shown->setPredecessor(1, lineNode); shown->setPredecessor(2, pixels ? art.node() : nullptr); }
                if (crowdTargets.size() == 1) { crowdTargets[0]->node->setPredecessor(1, lineNode); }
                if (modelReady) {
                    if (art.source()) { art.source()->setPredecessor(2, model.node()); }
                    present->setPredecessor(5003, model.node());
                    if (shown) { shown->setPredecessor(3, model.node()); }
                }
                const float W = float(sceneWidth), H = float(sceneHeight);
                HairView& v = gSettings.view;
                v.forward = vec3(-std::sin(yaw) * std::cos(pitch), -std::sin(pitch), -std::cos(yaw) * std::cos(pitch));
                v.eye = target - v.forward * dist;
                v.right = vec3(0.0f, 1.0f, 0.0f).cross(v.forward).normal();
                v.up = v.forward.cross(v.right);
                v.tanY = std::tan(0.3f);
                if (touchUi) { v.tanY /= heldSide(); }
                v.tanX = v.tanY * W / H;
                v.targetHeight = H;
                v.shiftX = (gArgs.shot.empty() || gArgs.panel) && panelVisible && panel ? (panel->rect().width - (maker ? maker->rect().width : 0.0f)) / float(recordWidth ? recordWidth : uint32_t(gArgs.width)) : 0.0f;
                v.shiftY = 0.0f;
                if (touchUi) {
                    v.shiftX = freeArea.x * 2.0f + freeArea.width - 1.0f;
                    v.shiftY = 1.0f - freeArea.y * 2.0f - freeArea.height;
                }
                v.light = (vec3(0.0f, 0.7f, 0.0f) - v.forward - v.right * 0.45f).normal();
                v.covers = cover == Cover::NONE ? ~0u : 1u << hat.sideOf(v, headRotation);
                v.material = nullptr;
                if (hairLook == Look::DYE) { dye.apply(&v, toScreen(dyePick), gSettings.dyeFrom, gSettings.dyeStreaks); }
                if (head != HairBatch::NONE) {
                    hair->setShape(head, gSettings.shape);
                    hair->show(head, v);
                }
                HairView tile = v;
                tile.tanX = tile.tanY = v.tanY * float(crowdColumns);
                tile.targetHeight = float(gArgs.tile * crowdColumns);
                uint32_t drawn = 0;
                for (uint32_t i = 0; i < crowd.size(); ++i) {
                    if ((frame + i) % gArgs.drawEvery != 0) { continue; }
                    const uint32_t cell = gArgs.together ? drawn : 0;
                    tile.shiftX = (float(cell % crowdColumns) * 2.0f + 1.0f) / float(crowdColumns) - 1.0f;
                    tile.shiftY = 1.0f - (float(cell / crowdColumns) * 2.0f + 1.0f) / float(crowdColumns);
                    hair->setShape(crowd[i], gSettings.shape);
                    if (hairLook == Look::MIX) {
                        // 물들인 머리는 하나 걸러 다른 색 — 셰이더 값은 머리마다라 같은 콜.
                        tile.material = nullptr;
                        tile.toon.enabled = i % 3 == 1;
                        if (i % 3 == 2) { dye.apply(&tile, i % 2 ? vec3(0.85f, 0.30f, 0.45f) : toScreen(dyePick), gSettings.dyeFrom, gSettings.dyeStreaks); }
                    }
                    hair->show(crowd[i], tile, gArgs.together ? 1 : drawn + 1);
                    ++drawn;
                }
                if (!hair->commit()) { fail("hair commit"); return; }
                if (maker && (editor.mode == EditMode::CLUMPS || editor.mode == EditMode::COMB) && !clumpsPending && head != HairBatch::NONE) { clumpReader = this; clumpsPending = hair->readClumps(head, &BoardApp::onClumps, this); }
            }

            /// 머리를 움직이고 헤어의 시간을 seconds 만큼 보냄.
            void moveHead(float seconds) {
                if (!hair) { return; }
                moved += seconds;
                if (gArgs.move > 0.0f && moved > gArgs.move) { headMotion = HeadMotion::STILL; }
                constexpr float EASE_SECONDS = 1.0f;
                motionEase += (playing == headMotion ? seconds : -seconds) / EASE_SECONDS;
                if (motionEase > 1.0f) { motionEase = 1.0f; }
                if (motionEase <= 0.0f) { motionEase = 0.0f; motionPhase = 0.0f; playing = headMotion; }
                // 고개만 돌리는 것은 한 바퀴 2.5 초.
                const bool slow = playing == HeadMotion::TURN || playing == HeadMotion::NOD || playing == HeadMotion::TILT;
                const float phase = motionPhase + seconds * gSettings.motionSpeed * (slow ? 0.4f : 1.0f);
                motionPhase = phase - std::floor(phase);
                const float turn = 2.0f * 180.0f * DEG, size = gSettings.motionSize * motionEase * motionEase * (3.0f - 2.0f * motionEase), wave = std::sin(turn * motionPhase);
                vec3 position(0.0f, 0.0f, 0.0f);
                // 판에서 정한 고개는 서서히.
                const float goal[3] = { gSettings.lookYaw * DEG, gSettings.lookPitch * DEG, gSettings.lookRoll * DEG }, most = 40.0f * DEG * seconds;
                for (uint32_t i = 0; i < 3; ++i) {
                    const float left = goal[i] - look[i];
                    look[i] += left > most ? most : left < -most ? -most : left;
                }
                float headYaw = dragYaw + look[0], headPitch = dragPitch + look[1], headRoll = look[2];
                switch (playing) {
                case HeadMotion::STILL: motionPhase = 0.0f; break;
                case HeadMotion::TURN: headYaw += 30.0f * DEG * size * wave; break;
                case HeadMotion::NOD: headPitch += 15.0f * DEG * size * wave; break;
                case HeadMotion::TILT: headRoll += 15.0f * DEG * size * wave; break;
                case HeadMotion::WALK:
                    // 한 바퀴 = 두 걸음.
                    position = vec3(0.12f * wave, 0.12f * std::cos(2.0f * turn * motionPhase), 0.0f) * size;
                    headYaw += 4.0f * DEG * size * wave;
                    break;
                case HeadMotion::JUMP: {
                    // 앞 반 바퀴는 뛰어오르고 뒤 반은 서 있음.
                    const float t = motionPhase * 2.0f;
                    if (t < 1.0f) { position.y = 1.5f * size * 4.0f * t * (1.0f - t); }
                    break;
                }
                default: YR_DEBUG_ALERT("hairboard: 모르는 머리 움직임", unsigned(playing)); return;
                }
                if (modelReady && gSettings.view.scalpOnly) {
                    // 사람이 돌릴 만한 만큼. 끌어 돌린 값도 여기까지.
                    const float most[3] = { 60.0f * DEG, 30.0f * DEG, 45.0f * DEG };
                    float* const turned[3] = { &headYaw, &headPitch, &headRoll };
                    for (uint32_t i = 0; i < 3; ++i) { *turned[i] = *turned[i] < -most[i] ? -most[i] : *turned[i] > most[i] ? most[i] : *turned[i]; }
                    dragYaw = dragYaw < -most[0] ? -most[0] : dragYaw > most[0] ? most[0] : dragYaw;
                    dragPitch = dragPitch < -most[1] ? -most[1] : dragPitch > most[1] ? most[1] : dragPitch;
                }
                const quat rotation = quat::rotationByUnit(vec3(0, 1, 0), headYaw) * quat::rotationByUnit(vec3(1, 0, 0), headPitch) *
                                      quat::rotationByUnit(vec3(0, 0, 1), headRoll);
                headPosition = modelReady && gSettings.view.scalpOnly ? position + model.turn(rotation) : position;
                headRotation = rotation;
                bodyPosition = position;
                HairMotion m = gSettings.motion;
                m.step = 1.0f / gSettings.simRate;
                m.gravity = vec3(0.0f, -gSettings.gravity, 0.0f);
                m.wind = vec3(std::sin(gSettings.windYaw * DEG), 0.0f, std::cos(gSettings.windYaw * DEG)) * gSettings.windSpeed;
                if (moved < gArgs.limitsOn || moved >= gArgs.limitsOff) { limits = Limits::NONE; cover = Cover::NONE; }
                HairLimit list[HairBatch::MAX_LIMITS];
                uint32_t listCount = 0;
                if (cover == Cover::NONE && (limits == Limits::HAT || limits == Limits::HAT_BODY)) {
                    HairLimit& hat = list[listCount++];
                    hat.kind = HairLimit::Kind::KEEP_IN;
                    hat.onHead = true;
                    hat.radii = groom.headRadii * gSettings.hatSize;
                    hat.position = vec3(0.0f, gSettings.hatUp, 0.0f);
                    hat.rotation = quat::rotationByUnit(vec3(1, 0, 0), -gSettings.hatTilt * DEG);
                    hat.cut = gSettings.hatBrim;
                }
                if (limits == Limits::BODY || limits == Limits::HAT_BODY) {
                    // 몸은 머리를 따라 옮겨지되 돌지 않음.
                    if (modelReady) {
                        model.body(position, list + listCount);
                        listCount += HeadModel::BODY_LIMITS;
                    }
                    else {
                        HairLimit& neck = list[listCount++];
                        neck.position = position + vec3(0.0f, -1.25f, -0.15f);
                        neck.radii = vec3(0.42f, 0.70f, 0.42f);
                        HairLimit& shoulders = list[listCount++];
                        shoulders.position = position + vec3(0.0f, -2.25f, -0.15f);
                        shoulders.radii = vec3(1.75f, 0.62f, 0.68f);
                    }
                }
                if (limits == Limits::HAND) {
                    HairLimit& hand = list[listCount++];
                    hand.position = vec3(0.95f, -0.9f, 1.1f * std::sin(2.0f * moved));
                    hand.radii = vec3(0.3f, 0.3f, 0.3f);
                }
                if (head != HairBatch::NONE) {
                    setLimits(head, list, listCount);
                    hair->setHeadPose(head, headPosition, rotation);
                    hair->setMotion(head, m);
                    if (simulate) { hair->advance(head, seconds); }
                }
                for (uint32_t i = 0; i < crowd.size(); ++i) {
                    if ((frame + i) % gArgs.simEvery != 0) { continue; }
                    // 저마다 다른 쪽을 봄.
                    hair->setHeadPose(crowd[i], position, quat::rotationByUnit(vec3(0, 1, 0), 0.7f * float(i)) * rotation);
                    hair->setMotion(crowd[i], m);
                    setLimits(crowd[i], list, listCount);
                    hair->advance(crowd[i], gArgs.tick * float(gArgs.simEvery));
                }
            }

            /// 가두는 제한과 덮개는 함께 못 쓰므로 없앨 것부터.
            void setLimits(uint32_t to, const HairLimit* list, uint32_t count) {
                if (cover == Cover::NONE) { hair->setCovers(to, nullptr, 0); }
                hair->setLimits(to, list, count);
                if (cover != Cover::NONE) { hair->setCovers(to, hatCovers[cover == Cover::MASK ? 1 : 0], PictureHat::SIDES); }
            }

            void showValue(const char* path, const char* text, int order) {
                const Path key(path);
                const String now = DebugParam::get<String, UiText>(key, String(text), order);
                if (now.view() != StringView(text)) { DebugParam::request<String>(key, String(text)); }
                DebugParam::lock(key, VALUE_LOCK);
            }

            void resetView() {
                yaw = START_YAW; pitch = START_PITCH; dist = START_DIST; target = vec3(0.0f, START_TARGET_Y, 0.0f);
                dragYaw = 0.0f; dragPitch = 0.0f;
            }

            /// 빈 자리의 짧은 변이 창 높이의 몇 배인가. 그 변에 PC 의 창 높이만큼이 담김.
            float heldSide() const {
                const float across = freeArea.width * float(recordWidth ? recordWidth : uint32_t(gArgs.width)) / float(recordHeight ? recordHeight : uint32_t(gArgs.height));
                return across < freeArea.height ? across : freeArea.height;
            }

            void zoom(float times) {
                dist *= times;
                if (dist < 1.6f) { dist = 1.6f; }
                if (dist > 30.0f) { dist = 30.0f; }
            }

            void turnView(const vec2& move) {
                yaw += move.x * 0.01f / editor.scale;
                pitch += move.y * 0.01f / editor.scale;
                if (pitch < -1.45f) { pitch = -1.45f; }
                if (pitch > 1.45f) { pitch = 1.45f; }
            }

            /// 손가락 → 왼쪽 버튼 하나(cursor·down). 쓰는 손가락이 없으면 false. 둘이면 여기서 보기를 바꿈.
            bool readFingers(Window& w, vec2* cursor, bool* down) {
                const Touch* on[2] = { nullptr, nullptr };
                bool any = false, quick = false;
                const int64_t seen = lastTouch;
                for (const Touch& t : w.touches()) {
                    if (t.id > lastTouch) { lastTouch = t.id; }
                    // 한 프레임 안에 눌렀다 뗀 것도 톡 누른 것.
                    if (t.isUpNow() && t.id > seen && finger == Finger::NONE && !onPanel(t.pos)) { quick = true; fingerLast[0] = t.pos; }
                    if (!t.isPressed()) { continue; }
                    if (t.isPressedNow() && !onPanel(t.pos) && finger != Finger::DONE && t.id != fingerIds[0] && t.id != fingerIds[1]) {
                        for (int i = 0; i < 2; ++i) { if (fingerIds[i] < 0) { fingerIds[i] = t.id; fingerLast[i] = t.pos; break; } }
                    }
                    for (int i = 0; i < 2; ++i) { if (t.id == fingerIds[i]) { on[i] = &t; any = true; } }
                }
                switch (finger) {
                case Finger::NONE:
                    if (!any && !quick) { fingerIds[0] = fingerIds[1] = -1; return false; }
                    finger = !any ? Finger::TAP : on[0] && on[1] ? Finger::PINCH : Finger::WAIT;
                    fingerFrom = fingerLast[0];
                    break;
                case Finger::WAIT:
                    if (on[0] && on[1]) { finger = Finger::PINCH; }
                    else if (!on[0]) { finger = Finger::TAP; }
                    else if ((on[0]->pos - fingerFrom).length() > 6.0f * editor.scale) { finger = Finger::PRESS; }
                    break;
                case Finger::PRESS:
                    if (!on[0]) { finger = any ? Finger::DONE : Finger::NONE; }
                    else if (on[1]) { finger = Finger::PINCH; }
                    break;
                case Finger::TAP: finger = any ? Finger::DONE : Finger::NONE; break;
                case Finger::PINCH: if (!on[0] || !on[1]) { finger = any ? Finger::DONE : Finger::NONE; } break;
                case Finger::DONE: if (!any) { finger = Finger::NONE; } break;
                default: YR_DEBUG_ALERT("hairboard: 모르는 손가락 상태"); return false;
                }
                if (!any && finger != Finger::TAP) { fingerIds[0] = fingerIds[1] = -1; }
                *down = finger == Finger::PRESS || finger == Finger::TAP;
                if (finger == Finger::PINCH && drag == Drag::NONE) {
                    // 두 손가락: 벌리면 가까이, 함께 끌면 돌려 봄(심기·다발처럼 한 손가락이 고치는 데 쓰일 때도 돌릴 수 있게).
                    const float before = (fingerLast[1] - fingerLast[0]).length(), after = (on[1]->pos - on[0]->pos).length();
                    if (before > 1.0f && after > 1.0f) { zoom(before / after); }
                    turnView((on[0]->pos + on[1]->pos - fingerLast[0] - fingerLast[1]) * 0.5f);
                }
                for (int i = 0; i < 2; ++i) { if (on[i]) { fingerLast[i] = on[i]->pos; } }
                if (finger == Finger::TAP) { fingerLast[0] = fingerFrom; }
                // 누른 프레임에는 처음 닿은 자리, 뗀 프레임에는 마지막 자리.
                *cursor = finger == Finger::WAIT || (finger == Finger::PRESS && drag == Drag::NONE) ? fingerFrom : fingerLast[0];
                return true;
            }

            bool onPanel(const vec2& at) const {
                for (const ui::Element* const e : { touchUi && tab != Tab::VALUES ? nullptr : panel, touchUi && (tab == Tab::NONE || tab == Tab::VALUES) ? nullptr : maker, bar }) {
                    if (!panelVisible || !e) { continue; }
                    const ui::Rect r = e->rect();
                    if (at.x >= r.x && at.x < r.x + r.width && at.y >= r.y && at.y < r.y + r.height) { return true; }
                }
                return false;
            }

            /// 커서 밑에 심음. 두피가 아니면 false.
            bool planting(const vec2& cursor, bool begin) {
                switch (editor.plant(cursor, &gSettings.parts, begin)) {
                case StyleEditor::Planting::MISSED: return false;
                case StyleEditor::Planting::WAITING: return true;
                case StyleEditor::Planting::PLANTED: redo = Redo::GROW; return true;
                case StyleEditor::Planting::FULL: say("더 심을 수 없음(가닥이 너무 많음)"); return true;
                default: YR_DEBUG_ALERT("hairboard: 모르는 심기 결과"); return false;
                }
            }

            uint32_t unevenAt = 0;
            bool fingerDown = false, pickMany = false;
            void handleInput(Window& w) {
                vec2 cursor = w.cursorPos();
                bool down = w.isKeyDown(MouseButton::LEFT), downNow = w.isKeyDownNow(MouseButton::LEFT);
                const bool fingers = touchUi && readFingers(w, &cursor, &down);
                if (fingers) {
                    downNow = down && !fingerDown;
                    if (downNow || !down) { lastCursor = cursor; }
                }
                fingerDown = fingers && down;
                const bool overPanel = !fingers && onPanel(cursor);
                const vec2 move = cursor - lastCursor;
                lastCursor = cursor;
                dragPath += move.length();
                editor.hover = overPanel || (touchUi && (!fingers || finger == Finger::PINCH || finger == Finger::DONE)) || (drag != Drag::NONE && drag != Drag::PLANT) ? vec2(-1.0e6f, -1.0e6f) : cursor;
                if (drag == Drag::NONE && !overPanel) {
                    if (downNow) {
                        dragPath = 0.0f;
                        drag = editing() && editor.press(cursor, gSettings.parts, pickMany || w.isKeyDown(Key::LEFT_SHIFT) || w.isKeyDown(Key::RIGHT_SHIFT)) ? Drag::HANDLE : Drag::ORBIT;
                        if (drag == Drag::HANDLE && editor.mode == EditMode::TIES) { followTie(); }
                        if (drag == Drag::HANDLE && editor.mode == EditMode::COMB) { followClump(); }
                        if (editing() && editor.mode == EditMode::PLANT && planting(cursor, true)) { drag = Drag::PLANT; }
                    }
                    else if (w.isKeyDownNow(MouseButton::RIGHT)) { drag = Drag::PAN; }
                    else if (w.isKeyDownNow(MouseButton::MIDDLE)) { drag = Drag::HEAD; }
                }
                if (drag == Drag::PLANT) {
                    if (!down) { drag = Drag::NONE; }
                    else { planting(cursor, false); }
                }
                if (drag == Drag::HANDLE) {
                    if (editor.drag(cursor, &gSettings.parts)) { dragged(); }
                    if (!down) { editor.release(); drag = Drag::NONE; }
                }
                // 끌지 않고 뗐으면 누른 것 — 그 자리의 다발을 고름.
                if (drag == Drag::ORBIT && !down && finger != Finger::PINCH && dragPath < 4.0f && editing() && (editor.mode == EditMode::CLUMPS || editor.mode == EditMode::COMB)) {
                    editor.pick(cursor, pickMany || w.isKeyDown(Key::LEFT_SHIFT) || w.isKeyDown(Key::RIGHT_SHIFT));
                    followClump();
                }
                if ((drag == Drag::ORBIT && !down) || (drag == Drag::PAN && !w.isKeyDown(MouseButton::RIGHT)) ||
                    (drag == Drag::HEAD && !w.isKeyDown(MouseButton::MIDDLE))) { drag = Drag::NONE; }
                if (drag == Drag::ORBIT) { turnView(move); }
                if (drag == Drag::HEAD) {
                    dragYaw -= move.x * 0.007f;
                    dragPitch += move.y * 0.007f;
                    if (dragPitch < -1.2f) { dragPitch = -1.2f; }
                    if (dragPitch > 1.2f) { dragPitch = 1.2f; }
                }
                if (drag == Drag::PAN) {
                    const HairView& v = gSettings.view;
                    target = target - v.right * (move.x * dist * 0.001f) + v.up * (move.y * dist * 0.001f);
                }
                const float wheel = w.scroll().y;
                if (wheel != 0.0f && !overPanel) {
                    zoom(std::pow(0.9f, wheel));
                }
                if ((w.isKeyDownNow(Key::F) && !typing()) || DebugParam::popTrigger(P_RESET, 4)) { resetView(); }
                if (w.isKeyDownNow(Key::TAB) && panel && !touchUi) {
                    panelVisible = !panelVisible;
                    panel->setProperty("visible", panelVisible ? "true" : "false");
                    if (maker) { maker->setProperty("visible", panelVisible ? "true" : "false"); }
                }
            }

            static void onShot(const ReadbackResult& r, void* user) {
                BoardApp* app = static_cast<BoardApp*>(user);
                String path(gArgs.shot.view());
                if (gArgs.clip > 1) {
                    // 이어 찍기: 이름 끝(.png 앞)에 차례를 붙임.
                    char tail[16];
                    std::snprintf(tail, sizeof(tail), "_%03u.png", unsigned(app->shotIndex));
                    const size_t length = std::strlen(gArgs.shot.cStr());
                    const bool dotted = length > 4 && std::strcmp(gArgs.shot.cStr() + length - 4, ".png") == 0;
                    path = String(StringView(gArgs.shot.cStr(), dotted ? length - 4 : length)) + tail;
                }
                if (r.result != GfxResult::OK || !stbi_write_png(path.cStr(), int(r.width), int(r.height), 4, r.data, int(r.rowBytes))) { app->shotDone = true; app->fail("shot"); return; }
                if (++app->shotIndex < gArgs.clip) { app->shotState = ShotState::COPY; return; }
                app->shotDone = true;
                LOGWITH("[hairboard] shot", gArgs.shot, r.width, r.height, "count", gArgs.clip);
                Window::getMainWindow().close();
            }

            void update(Duration) override {
                if (failed) { return; }
                Window& w = Window::getMainWindow();
                if (!ready) {
                    if (!gArgs.error.empty()) {
                        LOGERROR("[hairboard]", gArgs.error);
                        fail("arguments");
                        return;
                    }
                    if (!Graphics::isDeviceReady()) { return; }   // WebGPU 는 장치가 비동기로 옴
                    if (!setup()) { return; }
                    ready = true;
                }
                uint32_t pw = recordWidth, ph = recordHeight;
                if (pw == 0 || ph == 0) {
                    int iw = 0, ih = 0;
                    w.getSize(&iw, &ih);
                    pw = uint32_t(iw > 0 ? iw : 0);
                    ph = uint32_t(ih > 0 ? ih : 0);
                }
                if (pw == 0 || ph == 0) { return; }
                doAct(w);
                if (failed) { return; }
                readPanel();
                if (!maker) { updateFiles(); }
                updateMaker(w);
                handleInput(w);
                ++frame;
                // --shot 은 시간을 프레임마다 똑같이 보내고, 찍어 읽는 동안은 멈춤 — 같은 인자면 같은 그림.
                bool copyShot = false;
                float seconds = 0.0f;
                if (shotNode) {
                    switch (shotState) {
                    case ShotState::WARM: {
                        const uint32_t ticks = uint32_t(gArgs.at / gArgs.tick + 0.5f);
                        if (frame <= ticks) { seconds = gArgs.tick; }
                        if (frame >= 3 && frame >= ticks) { copyShot = true; shotState = ShotState::READ; }
                        break;
                    }
                    case ShotState::COPY: seconds = 2.0f * gArgs.tick; copyShot = true; shotState = ShotState::READ; break;
                    case ShotState::READ: Graphics::readback(shotCopy, &BoardApp::onShot, this); shotState = ShotState::WAIT; break;
                    case ShotState::WAIT: break;
                    default: YR_DEBUG_ALERT("hairboard: 모르는 찍기 상태", unsigned(shotState)); return;
                    }
                    if (gArgs.uneven > 0.0f && seconds > 0.0f) {
                        const float turn = std::fmod(float(unevenAt++) * 0.6180340f, 1.0f);
                        seconds = gArgs.tick * (1.0f + gArgs.uneven * (2.0f * turn - 1.0f));
                    }
                }
                else {
                    const TimePoint now = TimePoint::now();
                    if (frame > 1) { seconds = float(double((now - lastTime).nanoseconds()) / 1e9); }
                    lastTime = now;
                }
                moveHead(seconds);
                refresh();
                if (failed) { return; }
                if (frame == (gArgs.acts.empty() ? 1u : gArgs.frames) && !gArgs.save.empty() && hair && !saveStyle(gArgs.save.cStr())) { fail("save"); return; }
                {
                    char buf[96];
                    std::snprintf(buf, sizeof(buf), "%u · %u · %u", unsigned(groom.guides().size()), unsigned(groom.clumps().size()), unsigned(groom.strands().size()));
                    showValue(P_INFO_COUNTS, buf, 90);
                    const FrameStats fs = Context::frameStats();
                    std::snprintf(buf, sizeof(buf), "%.0f fps, %.2f ms", double(fs.fps), double(fs.frameTime.nanoseconds()) / 1e6);
                    showValue(P_INFO_FRAME, buf, 91);
                }
                paramView.update();
                if (touchUi) { layoutTouch(w, float(pw), float(ph)); }
                else { root.setTarget(ui::Rect{ 0, 0, float(pw), float(ph) }); }
                root.update();
                input.feed(w);
                root.update();
                root.buildDrawList(&list);
                overlay.clear();
                if (editing()) {
                    editor.view = &gSettings.view;
                    editor.groom = &groom;
                    editor.headPosition = headPosition;
                    editor.headRotation = headRotation;
                    editor.width = float(shotNode ? uint32_t(gArgs.width) : pw);
                    editor.height = float(shotNode ? uint32_t(gArgs.height) : ph);
                    editor.draw(&overlay, gSettings.parts);
                }
                if (copyShot) { shotNode->copyColorAfter(0, shotCopy); }
                if (gArgs.frames > 0 && frame >= gArgs.frames && (!shotNode || shotDone)) {
                    const FrameStats fs = Context::frameStats();
                    LOGWITH("[hairboard] frames", frame, "backend", backendName(), "alerts", debugAlertCount(), "fps", fs.fps);
                    // GPU 측정(환경 변수 YR_GPU_PROFILE=1)이 켜져 있으면 노드마다 한 번 도는 평균.
                    const GpuProfile p = Context::gpuProfile();
                    if (p.reason == GfxReason::NONE) {
                        LOGWITH("[hairboard] gpu clock", p.gpuClockMHz, "memory", p.memoryClockMHz, "crowd", gArgs.crowd, "tile", gArgs.tile, "draw every", gArgs.drawEvery, "sim every", gArgs.simEvery,
                                "strands", groom.strands().size(), "guides", groom.guides().size());
                        for (const GpuProfileEntry& e : p.entries) {
                            LOGWITH("[hairboard] gpu", static_cast<const char*>(e.name), "ms", e.averageMs, "vertex", e.vertexInvocations, "fragment", e.fragmentInvocations, "compute", e.computeInvocations);
                        }
                    }
                    w.close();
                }
            }

            /// 머리 여럿(--crowd)일 때는 모델 없이 헤어의 바탕(같은 겉면)만.
            void drawModel(RenderPass& pass) {
                if (modelReady && gSettings.view.scalpOnly) { model.draw(pass, gSettings.view, bodyPosition); }
            }

            /// 머리 하나 전부. 2D 모자는 헤어의 뒤와 앞 사이에.
            void drawHead(RenderPass& pass, uint32_t group) {
                drawModel(pass);
                if (!hair) { return; }
                // 찍을 때 창 쪽은 크기가 다를 수 있음.
                const bool linesFit = gSettings.view.outline == HairOutline::SCREEN && crowd.empty() && pass.width() == sceneWidth && pass.height() == sceneHeight;
                if (cover == Cover::NONE) {
                    hair->draw(pass, group);
                    if (linesFit) { lines.draw(pass, gSettings.view); }
                    return;
                }
                const HairSide sides[2] = { HairSide::BEHIND, HairSide::FRONT };
                for (HairSide side : sides) {
                    hair->draw(pass, group, side);
                    if (linesFit) { lines.draw(pass, gSettings.view, side); }
                    if (side == HairSide::BEHIND) { hat.draw(pass, gSettings.view, headPosition, headRotation); }
                }
            }

            /// 머리, 또는 그것을 픽셀아트로 정리한 것.
            void drawScene(RenderPass& pass, uint32_t group) {
                if (!hair || gSettings.pixel < 1.0f || !art.source()) { drawHead(pass, group); return; }
                const float size = std::floor(gSettings.pixel);
                art.draw(pass, 0.0f, 0.0f, float(art.output().width()) * size, float(art.output().height()) * size);
            }

            /// 보드의 팔레트: 헤어의 단계 색들과 선, 살·옷·모자·눈의 색 몇.
            void setPalette() {
                if (gSettings.pixelPalette < 0.5f) { art.setPalette(nullptr, 0); return; }
                const vec3 base = gSettings.view.hairColor;
                const vec3 list[] = {
                    base, base * 0.75f, base * 0.52f, base * 0.28f, base * 1.22f, base * 1.55f + vec3(0.10f, 0.10f, 0.10f),
                    vec3(0.96f, 0.86f, 0.83f), vec3(0.93f, 0.74f, 0.72f), vec3(0.80f, 0.62f, 0.62f), vec3(0.92f, 0.55f, 0.55f),
                    vec3(0.97f, 0.97f, 0.97f), vec3(0.82f, 0.80f, 0.84f), vec3(0.62f, 0.60f, 0.68f), vec3(0.12f, 0.10f, 0.13f),
                    vec3(0.10f, 0.42f, 0.62f), vec3(0.05f, 0.24f, 0.40f), vec3(0.22f, 0.29f, 0.47f), vec3(0.25f, 0.33f, 0.52f), vec3(0.14f, 0.17f, 0.28f),
                    vec3(0.75f, 0.22f, 0.20f), vec3(0.88f, 0.34f, 0.24f), vec3(0.20f, 0.21f, 0.25f),
                };
                art.setPalette(list, uint32_t(sizeof(list) / sizeof(list[0])));
            }

            void recordAll(RenderPass& pass) {
                drawScene(pass, 0);
                if (overlay.itemCount() > 0) { renderer.record(pass, overlay); }
                renderer.record(pass, list);
            }

            void record(RenderPass& pass) override {
                recordWidth = pass.width();
                recordHeight = pass.height();
                if (!(shotNode && gArgs.panel)) { recordAll(pass); }
            }
        };
    }

    WindowCreationOptions HairBoard::windowOptions(int argc, char** argv) {
        WindowCreationOptions o;
        Args& a = gArgs;
        a.resume = argc < 2;
        for (int i = 1; i < argc && a.error.empty(); ++i) {
            const String s = argv[i];
            if (s == "--hidden") { a.hidden = true; continue; }
            if (s == "--panel") { a.panel = true; continue; }
            if (s == "--touch") { a.touch = true; continue; }
            if (s == "--resume") { a.resume = true; continue; }
            if (s == "--toon") { a.toon = true; continue; }
            if (s == "--gpu") { a.gpu = true; continue; }
            if (s == "--draw-sim") { a.drawSim = true; continue; }
            if (s == "--together") { a.together = true; continue; }
            if (i + 1 >= argc) { a.error = "unknown argument or missing value: " + s; break; }
            const char* v = argv[++i];
            char* end = nullptr;
            if (s == "--size") {
                unsigned w = 0, h = 0;
                char tail = 0;
                if (std::sscanf(v, "%ux%u%c", &w, &h, &tail) != 2 || w == 0 || h == 0 || w > 8192 || h > 8192) { a.error = String("bad --size ") + v; }
                else { a.width = int(w); a.height = int(h); }
            }
            else if (s == "--frames") {
                a.frames = uint32_t(std::strtoul(v, &end, 10));
                if (*end || a.frames == 0) { a.error = String("bad --frames ") + v; }
            }
            else if (s == "--crowd") {
                a.crowd = uint32_t(std::strtoul(v, &end, 10));
                if (*end || a.crowd > 2000) { a.crowd = 0; a.error = String("bad --crowd ") + v; }
            }
            else if (s == "--tile") {
                a.tile = uint32_t(std::strtoul(v, &end, 10));
                if (*end || a.tile < 16 || a.tile > 4096) { a.tile = 175; a.error = String("bad --tile ") + v; }
            }
            else if (s == "--draw-every" || s == "--sim-every") {
                const uint32_t n = uint32_t(std::strtoul(v, &end, 10));
                if (*end || n == 0 || n > 60) { a.error = "bad " + s + " " + v; }
                else if (s == "--draw-every") { a.drawEvery = n; }
                else { a.simEvery = n; }
            }
            else if (s == "--view") {
                const char* const names[4] = { "shaded", "merge", "clumps", "roots" };
                a.view = 0;
                while (a.view < 4 && std::strcmp(v, names[a.view]) != 0) { ++a.view; }
                if (a.view == 4) { a.view = 0; a.error = String("bad --view ") + v; }
            }
            else if (s == "--motion") {
                a.motion = 0;
                while (a.motion < MOTION_COUNT && std::strcmp(v, MOTION_NAMES[a.motion]) != 0) { ++a.motion; }
                if (a.motion == MOTION_COUNT) { a.motion = 0; a.error = String("bad --motion ") + v; }
            }
            else if (s == "--limits") {
                a.limits = 0;
                while (a.limits < LIMITS_COUNT && std::strcmp(v, LIMITS_NAMES[a.limits]) != 0) { ++a.limits; }
                if (a.limits == LIMITS_COUNT) { a.limits = LIMITS_COUNT; a.error = String("bad --limits ") + v; }
            }
            else if (s == "--cover") {
                a.cover = 0;
                while (a.cover < COVER_COUNT && std::strcmp(v, COVER_NAMES[a.cover]) != 0) { ++a.cover; }
                if (a.cover == COVER_COUNT) { a.cover = 0; a.error = String("bad --cover ") + v; }
            }
            else if (s == "--outline") {
                a.outline = 0;
                while (a.outline < OUTLINE_COUNT && std::strcmp(v, OUTLINE_NAMES[a.outline]) != 0) { ++a.outline; }
                if (a.outline == OUTLINE_COUNT) { a.outline = 0; a.error = String("bad --outline ") + v; }
            }
            else if (s == "--preset") {
                a.preset = 0;
                while (a.preset < PRESET_COUNT && std::strcmp(v, PRESET_NAMES[a.preset]) != 0) { ++a.preset; }
                if (a.preset == PRESET_COUNT) { a.preset = 0; a.error = String("bad --preset ") + v; }
                HairView chosen;
                chosen.setLook(HairLook(a.preset % 4), a.preset >= 4);
                a.form = uint32_t(chosen.form);
                a.toon = chosen.toon.enabled;
                a.paint = chosen.paint.enabled;
                gSettings.view.paint.dry = chosen.paint.dry;
                a.outline = uint32_t(chosen.outline);
            }
            else if (s == "--form") {
                a.form = 0;
                while (a.form < FORM_COUNT && std::strcmp(v, FORM_NAMES[a.form]) != 0) { ++a.form; }
                if (a.form == FORM_COUNT) { a.form = 0; a.error = String("bad --form ") + v; }
            }
            else if (s == "--look") {
                a.look = 0;
                while (a.look < LOOK_COUNT && std::strcmp(v, LOOK_NAMES[a.look]) != 0) { ++a.look; }
                if (a.look == LOOK_COUNT) { a.look = 0; a.error = String("bad --look ") + v; }
            }
            else if (s == "--head") {
                a.model = std::strcmp(v, "model") == 0;
                if (!a.model && std::strcmp(v, "plain") != 0) { a.error = String("bad --head ") + v; }
            }
            else if (s == "--style") {
                a.style = 0;
                while (a.style < STYLE_COUNT && std::strcmp(v, STYLE_NAMES[a.style]) != 0) { ++a.style; }
                if (a.style == STYLE_COUNT) { a.style = 0; a.error = String("bad --style ") + v; }
                else { applyTies(HairStyle(a.style)); }
            }
            else if (s == "--bangs") {
                a.bangs = 0;
                while (a.bangs < BANGS_COUNT && std::strcmp(v, BANGS_NAMES[a.bangs]) != 0) { ++a.bangs; }
                if (a.bangs == BANGS_COUNT) { a.bangs = 0; a.error = String("bad --bangs ") + v; }
                else { applyBangs(BangsStyle(a.bangs)); }
            }
            else if (s == "--fps") {
                const float n = std::strtof(v, &end);
                if (*end || !(n >= 5.0f && n <= 240.0f)) { a.error = String("bad --fps ") + v; }
                else { a.tick = 1.0f / n; }
            }
            else if (s == "--uneven") {
                a.uneven = std::strtof(v, &end);
                if (*end || !(a.uneven >= 0.0f && a.uneven < 1.0f)) { a.uneven = 0.0f; a.error = String("bad --uneven ") + v; }
            }
            else if (s == "--at") {
                a.at = std::strtof(v, &end);
                if (*end || !(a.at >= 0.0f && a.at <= 60.0f)) { a.at = 0.0f; a.error = String("bad --at ") + v; }
            }
            else if (s == "--limits-on" || s == "--limits-off") {
                (s == "--limits-on" ? a.limitsOn : a.limitsOff) = std::strtof(v, &end);
                if (*end) { a.error = "bad " + s + " " + v; }
            }
            else if (s == "--move") {
                a.move = std::strtof(v, &end);
                if (*end || !(a.move > 0.0f)) { a.move = 0.0f; a.error = String("bad --move ") + v; }
            }
            else if (s == "--clip") {
                a.clip = uint32_t(std::strtoul(v, &end, 10));
                if (*end || a.clip == 0 || a.clip > 999) { a.clip = 1; a.error = String("bad --clip ") + v; }
            }
            else if (s == "--yaw") { a.yaw = std::strtof(v, &end) * DEG; }
            else if (s == "--pitch") { a.pitch = std::strtof(v, &end) * DEG; }
            else if (s == "--dist") { a.dist = std::strtof(v, &end); }
            else if (s == "--shot") { a.shot = v; }
            else if (s == "--save") { a.save = v; }
            else if (s == "--act") { a.acts.pushBack(String(v)); }
            else if (s == "--load") {
                // 뒤에 오는 --set·--style·--bangs 가 읽은 값을 덮음.
                a.load = v;
                a.error = loadStyle(v);
                a.toon = gSettings.view.toon.enabled;
                a.form = uint32_t(gSettings.view.form);
                a.paint = gSettings.view.paint.enabled;
                a.style = uint32_t(HairStyle::CUSTOM);
                a.bangs = uint32_t(BangsStyle::CUSTOM);
            }
            else if (s == "--set") {
                const char* eq = std::strchr(v, '=');
                const Knob* found = nullptr;
                for (const Knob& k : KNOBS) {
                    if (eq && std::strlen(k.key) == size_t(eq - v) && std::strncmp(k.key, v, size_t(eq - v)) == 0) { found = &k; }
                }
                const float n = found ? std::strtof(eq + 1, &end) : 0.0f;
                if (!found || end == eq + 1 || *end || !(n >= found->low && n <= found->high)) { a.error = String("bad --set ") + v; }
                else { *found->value = n; }
            }
            else { a.error = "unknown argument: " + s; }
        }
        o.width = a.width;
        o.height = a.height;
        o.hidden = a.hidden;
        std::snprintf(o.titleu8, sizeof(o.titleu8), "hairboard (%s)", backendName());
        return o;
    }

    void HairBoard::start(int, char**) {
        if (gArgs.gpu) {
            Context::setGpuProfile(true);
            Context::setGpuProfileCompare(GpuProfileCompare::FRAME);
        }
        new BoardApp();   // 끝낼 때 스스로 지움
    }

    int HairBoard::exitCode() {
        LOGWITH("[hairboard] exit", gExit, "debug alerts", debugAlertCount());
        return gExit;
    }
}
