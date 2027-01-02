#ifndef YR_HAIR_BATCH_H_
#define YR_HAIR_BATCH_H_

// 헤어 묶음(spec-33, STRUCTURE 노드 HAIR_BATCH): 머리 여럿의 헤어를 함께 움직이고 그립니다. 머리가 몇이든 시뮬은 프레임에 디스패치 하나,
// 가닥 펴기는 셋입니다 — 가닥 하나를 뿌리에서 끝까지 도는 일은 차례라서, 머리마다 따로 내면 GPU 가 거의 놀며 그 시간만 기다립니다(재 봄 2026-12-27).
// 머리 하나만 있어도 이것을 씁니다.
//
//   HairBatch hair;                                // 컴퓨트 노드. 그리는 패스 노드들의 선행으로 겁니다(Skinning 과 같은 꼴)
//   hair.create();
//   style = hair.addStyle(groom);                  // 머리 모양(HairGroom). 같은 모양의 머리들이 함께 씀
//   head = hair.addHead(style);
//   present->setPredecessor(0, &hair);
//   매 프레임   hair.setHeadPose(head, position, rotation);  hair.advance(head, seconds);   // 움직일 머리만. 안 부르면 멈춰 있음
//              hair.show(head, view);                                                   // 이번 프레임에 그릴 머리만
//              hair.commit();                                                           // 마지막에 한 번
//   record 안   hair.draw(pass);                                                         // 머리 바탕 + 가닥 + 머리끈
//
// 시뮬과 그리기의 때는 머리마다 따로입니다: 시간을 몇 프레임씩 모아 advance 하고 그릴 프레임에만 show 하면 됩니다(가닥을 펴는 것은 그릴 머리만).
//
// 콜 수도 머리 수와 상관없습니다: 같은 타깃에 그릴 머리들(show 의 group)을 바탕·가닥·머리끈마다 인스턴싱 콜 하나로 그립니다. 머리들은 깊이
// 타깃으로 서로 가립니다. 머리마다 타깃을 따로 쓸 때만 group 을 나누면 됩니다.
// 한 group 에 가닥 수가 다른 머리 모양이 섞이면 가장 많은 것에 맞춰 돌고 모자란 만큼은 버립니다.
//
// 버퍼: 시뮬 상태는 머리마다 늘 있고(기준 가닥뿐이라 작음), 가닥 점은 한 프레임에 그리는 머리 수만큼만 있습니다(칸을 돌려 씀 — 큼). 그리기는 그
// 버퍼를 바로 읽습니다(정점 버퍼·CPU 왕복 없음). 바뀐 것이 없는 머리는 다시 계산하지 않습니다.
// 머리를 더하다 자리가 모자라거나 더 큰 머리 모양이 오면 상태 버퍼를 새로 만들어 모든 머리가 정지 자세로 돌아갑니다 — 수를 알면 reserveHeads 를 먼저.
//
// 시뮬: 움직이는 것은 기준 가닥뿐이고(백 개쯤) 가닥은 그것을 섞어 따라갑니다. 상태는 머리 좌표에 있고 머리가 움직인 만큼 거꾸로 옮겨 관성을
// 줍니다 — 뿌리는 늘 두피에 붙습니다. 묶음은 기준 가닥의 마디들을 잇고 그 자리는 마디들에서 나옵니다. 식은 hair_sim.glsl.
// 한 단계는 HairMotion::step 초, 한 번에 여덟 단계까지(그보다 긴 시간은 버림 — 느린 프레임에서 터지지 않게).
//
// 합침(정책): 다발 마디에서 가닥 폭의 합이 다발 폭의 mergeLow 배보다 작으면 가닥으로, mergeHigh 배보다 크면 한 덩어리로 그립니다(사이는 이어짐).
// 덩어리에서는 띠가 서로 덮을 만큼 넓어지고 음영·색이 다발 하나의 것이 됩니다. 세계 단위로 재므로 카메라가 움직여도 바뀌지 않습니다.
//
// 앞뒤: 머리카락끼리는 부딪치게 하지 않으므로 겹치는 자리는 깊이를 뿌리 고도로 보정해 순서를 정합니다(사용자 2026-12-27). 내려앉은 가닥은 위에서
// 난 것이 앞(머리 바깥쪽), 위로 날리는 가닥은 위에서 난 것이 뒤. 자리마다 가닥의 방향으로 부호가 이어지며 바뀝니다.
//
// 움직임 제한(HairLimit): 머리 말고도 머리카락이 못 들어가거나 못 나오는 도형을 머리마다 MAX_LIMITS 개까지 줍니다(setLimits). 모자는 가두는 것(KEEP_IN)
// 하나로, 뿌리에서 이어서 그 안에 든 마디를 눌러 붙잡고 챙(cut) 밑으로 나온 뒤는 자유롭게 둡니다. 목·어깨·손은 미는 것(KEEP_OUT). 시간을 보낼
// 때(advance) 먹습니다. 뿌리 고도의 깊이 보정도 제한의 면을 넘지 않습니다 — 도형을 실제로 그려지는 모자·손보다 크지 않게 두십시오.
// 도형은 그리지 않습니다(HairView::drawLimits 는 맞춰 보기용).
//
// 깊이 제한(HairCover): 깊이가 없는 2D 그림(모자 등)을 머리카락 사이에 끼웁니다. 정지 자세의 머리카락을 마스크에 비추어 덮이는 마디는 그림의 뒤, 아니면
// 앞이고, 한 번 정하면 움직여도 바뀌지 않습니다. 뒤로 판정된 마디는 머리에 굳습니다. 마스크는 화면에 나오는 그림과 달라도 됩니다(장식을 빼거나 넓힌 것).
//   cover = hair.addCover(c);  hair.setCovers(head, &cover, 1);
//   record 안   hair.draw(pass, 0, HairSide::BEHIND);  그림을 그림(깊이 시험 없이);  hair.draw(pass, 0, HairSide::FRONT);
// 그림이 여럿이면(앞모습·뒷모습) 판정도 저마다이고, HairView::covers 로 이번 보기에서 앞뒤에 칠 것을 고릅니다. 굳는 것은 어느 하나에라도 덮이면입니다.
// 비추는 것은 직교라, 원근이 센 보기에서는 그림 가장자리에서 조금 어긋납니다. 3D 모자는 움직임 제한만으로 됩니다(KEEP_IN 과 함께는 못 씀).
//
// 카툰(HairView::toon): 부드러운 음영 대신 그늘·기본·밝음·반사의 단계 색. 외곽선(HairView::outline)은 음영과 따로 켜고 두 방식 가운데 고릅니다.
//   SHELL   draw 가 가닥을 굵혀 뒤에 한 번 더 그림. 따로 할 일이 없고 덮개 사이에도 그대로 되지만 가닥 그리기가 두 번.
//   SCREEN  HairLines(yr_hair_lines.h)가 다발 번호를 따로 그린 뒤 화면에서 경계를 찾음. 굵기가 고르지만 화면 크기의 타깃과 패스가 하나씩 더 듦.
//
// 스타일: view.setLook(HairLook::ANIME) 한 줄로 아래의 꼴·카툰·외곽선을 함께 고릅니다. 둘째 인자가 true 면 그 스타일의 가벼운 판.
//
// 꼴(HairView::form): STRANDS 는 가닥마다 띠, CLUMPS 는 다발마다 띠 하나 — 같은 스타일의 가벼운 판입니다. LOCKS 는 다발을 애니메이션풍의 통통한 덩어리로
// (덩어리의 굵기는 다발의 것이라, 크고 적은 덩어리를 바라면 HairScatterOptions::clumpDensity 를 줄임). 둘 다 가닥은 다발의 굵기를 재는 몇 개만 펴므로
// 가닥이 아주 적은 다발은 빠질 수 있습니다(가닥 합치기와 같음).
//
// 색을 응용의 셰이더로: HairMaterial(yr_hair_material.h)을 만들어 HairView::material 에 둡니다. 기본 음영과 카툰도 같은 꼴의 엔진 것입니다.
//
// 패스: 깊이 타깃이 있어야 합니다(역 Z). MSAA 면 한 픽셀보다 가는 가닥을 덮은 만큼만 칠합니다(알파 투 커버리지).
// 저장 버퍼·컴퓨트가 없는 백엔드(GLES 3.0·WebGL 2)에서는 시뮬과 펴기를 그리기로 돕니다(setDrawSim). android 의 화면 회전은 아직 보지 않습니다(H4).
// tick 스레드 전용. 빌드 옵션 YERM_HAIR(코드 정의 YR_HAIR, 기본 ON)를 끄면 없습니다.

#include "../core/yr_array.h"
#include "../core/yr_gfx_pass.h"
#include "../core/yr_gfx_resource.h"
#include "../math/yr_math.h"
#include "yr_hair_draw_sim.h"
#include "yr_hair_material.h"

#include <cstdint>

namespace yr {
    class HairGroom;

    /// 가닥의 모양과 합침. 길이 단위는 머리 모양과 같습니다.
    struct HairShape {
        /// 다발 한가운데로 모으는 정도 0 ~ 1(끝에서).
        float clump = 0.86f;
        /// 모음이 뿌리에서 얼마나 빨리 시작하는가(작을수록 빨리).
        float clumpPower = 0.7f;
        /// 끝이 벌어지는 정도(0 이면 안 벌어짐).
        float splay = 0.0f;
        /// 다발끼리·가닥끼리의 길이 차 비율(0 이면 끝이 가지런함).
        float clumpLengthVary = 0.0f;
        float strandLengthVary = 0.0f;
        /// 가닥 반폭.
        float strandWidth = 0.006f;

        /// 합침 세기 0 ~ 1(0 이면 늘 가닥).
        float merge = 1.0f;
        /// 촘촘함(가닥 폭의 합 / 다발 폭)의 문턱.
        float mergeLow = 2.2f;
        float mergeHigh = 4.5f;
        /// 합친 띠의 굵기 배율(1.7 이면 이웃 띠와 넉넉히 겹침).
        float mergeWidth = 1.7f;

        bool operator==(const HairShape& o) const {
            return clump == o.clump && clumpPower == o.clumpPower && splay == o.splay && clumpLengthVary == o.clumpLengthVary &&
                   strandLengthVary == o.strandLengthVary && strandWidth == o.strandWidth && merge == o.merge && mergeLow == o.mergeLow &&
                   mergeHigh == o.mergeHigh && mergeWidth == o.mergeWidth;
        }
    };

    /// 시뮬 매개. 길이 단위는 머리 모양과 같고 시간은 초, 방향은 세계.
    struct HairMotion {
        vec3 gravity = vec3(0.0f, -60.0f, 0.0f);
        /// 바람의 속도와 그 흔들림(0 이면 고른 바람).
        vec3 wind = vec3(0.0f, 0.0f, 0.0f);
        float gust = 0.6f;
        /// 공기를 따라가는 빠르기(1/초). 크면 빨리 가라앉고 바람을 많이 탐.
        float drag = 3.0f;
        /// 마디를 정지 자세의 방향으로 당기는 세기(1/초², 뿌리에서 가장 세고 끝에서 0). 1500 을 넘으면 중력을 거스를 때 뭉개질 수 있음.
        float hold = 400.0f;
        /// 앞 마디에서 본 정지 자세의 굽은 꼴을 지키는 세기(1/초²). 600 을 넘으면 빠른 움직임에서 구불거림.
        float bend = 100.0f;
        /// 뒤 점이 당긴 만큼을 앞 점의 속도에서 돌려받는 비율 0 ~ 1(DFTL).
        float follow = 0.9f;
        /// 머리의 움직임을 타는 비율 0 ~ 1(0 이면 머리와 한 덩어리로 옮겨짐).
        float inertia = 1.0f;
        /// 한 단계의 길이(초). 길면 싸고 움직임이 거칢. advance 한 번이 정수 단계가 되게 맞추므로 이보다 짧거나 조금(0.15 배까지) 길 수 있음.
        float step = 1.0f / 120.0f;
    };

    /// 움직임 제한 하나: 잘린 타원체(머리말 「움직임 제한」).
    struct HairLimit {
        enum class Kind : uint32_t {
            /// 머리카락을 밖으로 밂.
            KEEP_OUT,
            /// 안에서 난 머리카락을 안에 가둠(모자). 머리마다 하나, 목록의 맨 앞에.
            KEEP_IN,
        };
        Kind kind = Kind::KEEP_OUT;
        /// true 면 자리·회전이 머리 좌표(머리와 함께 움직임), false 면 세계.
        bool onHead = false;
        vec3 position = vec3(0.0f, 0.0f, 0.0f);
        quat rotation;
        vec3 radii = vec3(1.0f, 1.0f, 1.0f);
        /// 도형의 y 축에서 이 높이(-1 ~ 1, 반지름에 대한 비)보다 위만 있음. 모자는 챙의 높이, -1 이면 통째.
        float cut = -1.0f;

        bool operator==(const HairLimit& o) const {
            return kind == o.kind && onHead == o.onHead && position == o.position && rotation == o.rotation && radii == o.radii && cut == o.cut;
        }
    };

    /// 깊이 제한 하나: 2D 그림이 머리카락을 덮는 자리(머리말 「깊이 제한」).
    struct HairCover {
        /// 픽셀마다의 덮는 정도(알파) — 위 줄부터. pixelBytes 바이트마다 하나, 줄은 rowBytes(0 이면 빈틈 없음). addCover 동안만 읽음.
        /// RGBA8 그림의 알파를 바로 쓰려면 mask = 픽셀 + 3, pixelBytes = 4.
        const uint8_t* mask = nullptr;
        uint32_t width = 0, height = 0;
        uint32_t pixelBytes = 1, rowBytes = 0;
        /// 이 값부터 덮은 것.
        uint8_t threshold = 128;
        /// 그림의 한가운데와, 거기서 오른쪽·위 가장자리까지(머리 좌표, 서로 곧게). 비추는 방향은 이 둘에 곧은 쪽.
        vec3 center = vec3(0.0f, 0.0f, 0.0f);
        vec3 right = vec3(1.0f, 0.0f, 0.0f);
        vec3 up = vec3(0.0f, 1.0f, 0.0f);
    };

    /// 무엇을 그리는가. 덮개가 없는 머리의 가닥은 모두 앞입니다.
    enum class HairSide : uint32_t {
        BOTH,
        /// 머리 바탕과, 그림 뒤의 가닥·머리끈.
        BEHIND,
        /// 그림 앞의 가닥·머리끈.
        FRONT,
    };

    /// 카툰 음영의 단계 색. 기본 단계의 색은 HairView::hairColor.
    struct HairToon {
        /// 이 색을 준 칸은 머리색에서 만듦.
        static vec3 automatic() { return vec3(-1.0f, -1.0f, -1.0f); }
        bool enabled = false;
        vec3 shadow = automatic(), light = automatic(), gloss = automatic();
        /// 밝기 0 ~ 1 가운데 그늘이 끝나는 자리, 밝음이 시작하는 자리.
        float shadowEdge = 0.42f, lightEdge = 0.80f;
        /// 반사 띠가 시작하는 자리(1 에 가까울수록 좁고, 1.1 이면 없음).
        float glossEdge = 0.99f;
        /// 단계 사이의 부드러움(0 이면 딱 끊김).
        float softness = 0.015f;
    };

    /// 그림체: 덩어리(HairForm::LOCKS) 하나를 붓질 하나로 칠합니다. 켜면 카툰을 켰는지와 상관없이 이것이고, 단계의 색과 문턱은 HairToon 의 칸들을 씁니다.
    /// 다른 꼴에서는 카툰과 같음.
    struct HairPaint {
        bool enabled = false;
        /// 붓털 자국의 세기(0 이면 매끈).
        float bristle = 1.0f;
        /// 붓질마다의 색 차.
        float variety = 1.0f;
        /// 붓질의 끝과 옆이 갈라지는 만큼. 0 이면 뜯지 않는 셰이더로 그려 더 쌈.
        float dry = 1.0f;
    };

    enum class HairOutline : uint32_t { NONE, SHELL, SCREEN };

    /// 머리카락을 그리는 꼴. 색(기본·카툰·HairMaterial)·외곽선·덮개는 어느 쪽에서나 같습니다.
    enum class HairForm : uint32_t {
        STRANDS,
        /// 다발 하나를 띠 하나로. 정점과 펴는 가닥이 크게 줄고, 가닥의 결 대신 매끈한 덩어리로 보입니다.
        CLUMPS,
        /// 다발 하나를 통통하고 끝이 뾰족한 덩어리로(애니메이션풍). 비용은 CLUMPS 와 같고, 카툰과 함께 쓰면 덩어리마다 그늘과 끊긴 윤기가 생깁니다.
        LOCKS,
    };
    static constexpr uint32_t HAIR_FORM_COUNT = 3;

    enum class HairViewMode : uint32_t {
        SHADED,
        /// 합침 정도(파랑 = 가닥, 주황 = 덩어리).
        MERGE,
        /// 다발마다 다른 색.
        CLUMPS,
        /// 뿌리 고도(파랑 = 아래, 노랑 = 위).
        ROOT_HEIGHT,
    };

    /// 그림의 스타일(HairView::setLook).
    enum class HairLook : uint32_t {
        /// 부드러운 음영.
        PLAIN,
        /// 단계 색과 외곽선.
        TOON,
        /// 통통하고 끝이 뾰족한 덩어리, 단계 색, 외곽선.
        ANIME,
        /// 붓으로 그린 그림: 덩어리마다 붓질 하나, 외곽선 없음.
        PAINT,
    };

    /// 보기와 머티리얼(자리·방향은 세계). 색은 화면(sRGB) 값.
    struct HairView {
        vec3 eye = vec3(0.0f, 0.0f, 5.0f);
        vec3 forward = vec3(0.0f, 0.0f, -1.0f);
        vec3 right = vec3(-1.0f, 0.0f, 0.0f);
        vec3 up = vec3(0.0f, 1.0f, 0.0f);
        float tanX = 0.3f, tanY = 0.3f;
        /// 그림 가운데를 옮길 만큼(NDC, 오른쪽·위가 양수). tanX·tanY 를 키우면 작아지므로, 둘로 타깃 안 어디에나 놓을 수 있음(잘라 내지는 않음).
        float shiftX = 0.0f, shiftY = 0.0f;
        float nearPlane = 0.05f;
        /// 빛 쪽 방향(단위).
        vec3 light = vec3(0.0f, 1.0f, 0.0f);
        float ambient = 0.28f;

        vec3 hairColor = vec3(0.47f, 0.26f, 0.15f);
        vec3 skinColor = vec3(0.90f, 0.74f, 0.65f);
        vec3 bandColor = vec3(0.20f, 0.30f, 0.55f);
        /// 다발끼리·가닥끼리의 밝기 차.
        float clumpTone = 0.25f;
        float strandTone = 0.30f;
        float gloss = 0.25f;
        float glossPower = 40.0f;
        /// 덩어리의 둥근 입체감.
        float clumpRound = 1.0f;
        HairToon toon;
        HairPaint paint;
        /// 색을 정하는 응용의 셰이더. nullptr 이면 엔진 것(toon.enabled 면 카툰). 위의 색·음영 칸들은 그 셰이더가 읽는 만큼만 먹음.
        /// mode 가 SHADED 가 아니면 쓰지 않음.
        HairMaterial* material = nullptr;
        /// 응용의 셰이더가 머리마다 읽는 값(셰이더의 view.custom0·custom1). 뜻은 응용이 정함.
        vec4 custom[2];
        HairForm form = HairForm::STRANDS;
        HairOutline outline = HairOutline::NONE;
        /// 외곽선의 색(HairToon::automatic() 이면 머리색을 아주 어둡게), 굵기(픽셀 — targetHeight 와 상관없이 그리는 타깃의 것),
        /// 겹친 다발 사이에도 선이 생기는 깊이 차(길이 단위, 클수록 바깥 윤곽만).
        vec3 outlineColor = HairToon::automatic();
        float outlineWidth = 1.5f;
        float outlineDepth = 0.06f;
        /// 뿌리 고도로 겹친 가닥의 앞뒤를 정하는 깊이 보정의 세기(길이 단위, 0 이면 끔) — 머리말 「앞뒤」.
        float rootOrder = 0.15f;
        /// 가닥을 그리는 마디 사이의 최대 길이(픽셀). 이보다 촘촘하면 마디를 건너뜀 — 작게 그리는 머리의 정점이 줄어듦. 0 이면 모두 그림.
        /// 함께 그리는 무리(group)는 가장 촘촘히 그려야 하는 머리에 맞춤.
        float segmentPixels = 12.0f;
        /// 그리는 타깃의 높이(픽셀). 가닥 합치기에만 쓰고, 0 이면 합치지 않음.
        float targetHeight = 0.0f;
        /// 가닥 합치기: 가닥이 이 폭(픽셀)보다 가늘게 보이면 여럿 가운데 하나만 그만큼 굵게 그림(폭이 이 값을 넘지 않는 만큼). 작게 그리는 머리의
        /// 정점·가닥 펴기·겹쳐 칠하기가 줄어듦. 다발마다 가닥이 넉넉할 때만.
        float strandPixels = 2.0f;
        /// 나눠 그릴 때 앞뒤에 치는 덮개, setCovers 의 차례로 비트 하나씩.
        uint32_t covers = ~0u;
        HairViewMode mode = HairViewMode::SHADED;
        bool drawHead = true;
        /// drawHead 가 두피만 칠함(가닥 사이로 비치는 바탕). 얼굴·목은 앱이 제 모델로 그릴 때 — HairGroom::setHeadMesh 에 준 것과 같은 자리에.
        bool scalpOnly = false;
        bool drawStrands = true;
        /// 묶음마다 머리끈.
        bool drawBands = true;
        /// 그릴 움직임 제한의 도형, 목록 차례로 비트 하나씩(맞춰 보기용).
        uint32_t drawLimits = 0;

        /// 스타일 하나를 고름: 꼴·카툰을 켤지·외곽선의 방식만 바꾸고 색과 나머지 값은 그대로 둡니다. 뒤에 칸을 따로 고쳐도 됩니다.
        /// light = 디테일을 줄인 가벼운 판: PLAIN·TOON 은 가닥 대신 다발 띠로, ANIME 는 외곽선 없이(가닥 그리기가 한 번), PAINT 는 끝을 뜯지 않고.
        void setLook(HairLook look, bool light = false) {
            form = look == HairLook::ANIME || look == HairLook::PAINT ? HairForm::LOCKS : light ? HairForm::CLUMPS : HairForm::STRANDS;
            toon.enabled = look != HairLook::PLAIN;
            paint.enabled = look == HairLook::PAINT;
            if (paint.enabled) { paint.dry = light ? 0.0f : 1.0f; }
            outline = look == HairLook::PLAIN || look == HairLook::PAINT || (look == HairLook::ANIME && light) ? HairOutline::NONE : HairOutline::SHELL;
        }
    };

    class HairBatch final : public ComputeGraph, ComputeRecorder, HairDrawSim::Listener {
    public:
        static constexpr uint32_t NONE = 0xFFFFFFFFu;
        static constexpr uint32_t MAX_LIMITS = 6;
        static constexpr uint32_t MAX_COVERS = 4;

        HairBatch();
        ~HairBatch() override;
        HairBatch(const HairBatch&) = delete;
        HairBatch& operator=(const HairBatch&) = delete;

        /// 이 백엔드에서 되는가(COMPUTE·STORAGE_BUFFER, 없으면 RGBA32_UINT 색 타깃).
        static bool supported();

        /// 셰이더·컴퓨트 파이프라인을 만듭니다. 실패는 알리고 false.
        bool create();
        /// 시뮬과 가닥 펴기를 컴퓨트 대신 그리기로 돌림(HairDrawSim). 컴퓨트나 저장 버퍼가 없는 백엔드는 저절로 이 길이고, 이것은 다른 데서 맞대 보고
        /// 재는 용도입니다. create 앞에서.
        void setDrawSim(bool on) noexcept { drawSimWanted = on; }

        /// 머리 모양을 더합니다(기른 뒤 뿌린 것). 쓸 수 없는 모양이면 알리고 NONE.
        uint32_t addStyle(const HairGroom& groom);
        /// 머리 모양을 바꿉니다. 그 모양의 머리들은 정지 자세로(기준 가닥이 그대로면 — 다시 뿌리거나 다발을 자르기만 했으면 — 움직이던 그대로). 쓸 수 없는 모양이면 알리고 false(앞 모양 그대로).
        bool setStyle(uint32_t style, const HairGroom& groom);

        /// 머리를 더합니다. 잘못된 모양이면 알리고 NONE.
        uint32_t addHead(uint32_t style);
        /// 번호는 다음 addHead 가 다시 씁니다.
        void removeHead(uint32_t head);
        /// 머리 수를 미리 잡음(머리말 「버퍼」).
        void reserveHeads(uint32_t count);

        void setShape(uint32_t head, const HairShape& shape);
        void setMotion(uint32_t head, const HairMotion& motion);
        /// 움직임 제한을 모두 바꿈(count 0 이면 없앰). 움직이는 도형은 프레임마다 새 자리로 — 수와 꼴이 그대로면 그 사이를 이어서 움직입니다.
        /// 너무 많거나 KEEP_IN 이 맨 앞이 아니거나 값이 틀리면 알리고 앞의 것 그대로.
        void setLimits(uint32_t head, const HairLimit* limits, uint32_t count);
        /// 덮개를 등록합니다(마스크를 베껴 둠). 여러 머리가 함께 씁니다. 틀린 값이면 알리고 NONE.
        uint32_t addCover(const HairCover& cover);
        /// 머리의 덮개를 모두 바꿈(count 0 이면 없앰). 바뀌었을 때만 다시 판정하고, 뒤 마디는 그 자리에서 정지 자세로 굳습니다.
        /// 너무 많거나 없는 번호거나 KEEP_IN 제한이 있으면 알리고 앞의 것 그대로.
        void setCovers(uint32_t head, const uint32_t* covers, uint32_t count);
        /// 머리의 자리와 회전(단위 사원수). 움직임은 시간을 보낼 때 관성이 됩니다. 순간 이동이면 뒤에 resetMotion 을 부릅니다.
        void setHeadPose(uint32_t head, const vec3& position, const quat& rotation);
        /// 시간을 보냅니다(초). 계산은 이 프레임의 컴퓨트 노드가 합니다. 프레임마다 조금씩 다른 시간은 고르게 펴서 씁니다(빠르기가 1 할 넘게 달라져야 따라 바꾸므로 그 안에서는 시간이 조금 다르게 갈 수 있음).
        void advance(uint32_t head, float seconds);
        /// 정지 자세로 되돌리고 멈춥니다.
        void resetMotion(uint32_t head);
        /// 이번 프레임에 이 머리를 그립니다. 머리 하나에 보기는 하나. group = 함께 그릴 무리(타깃마다 하나).
        void show(uint32_t head, const HairView& view, uint32_t group = 0);
        /// 이번 프레임에 그리는 머리의 다발 곡선을 읽어 옵니다(고르고 고치는 도구용). commit 뒤에 부르고, 몇 프레임 뒤 callback 이 받습니다.
        /// 받는 것은 vec4 의 열: 다발마다 CLUMP_POINTS 개의 한가운데(머리 좌표, 길이 줄이기 전 — HairClump::end), 그 뒤로 다발마다 CLUMP_POINTS 개의 상태(x = 굵기).
        /// 그리지 않는 머리면 false 이고 callback 은 불리지 않습니다.
        bool readClumps(uint32_t head, ReadbackCallback callback, void* user);
        /// 다발 곡선의 점 수.
        static constexpr uint32_t CLUMP_POINTS = 25;
        /// 위의 것을 모아 GPU 로 올립니다. 프레임마다 다른 것을 다 부른 뒤 한 번. 실패하면 알리고 false(이 프레임은 그리지 않음).
        bool commit();

        /// 화면 패스·오프스크린 패스의 기록 콜백 안에서 부릅니다. 그리는 패스 노드는 이 노드를 선행으로 두어야 합니다. 이번 commit 전에 그
        /// group 으로 show 한 머리가 없으면 아무것도 하지 않습니다.
        /// side 를 나누어 두 번 부르면 그 사이에 2D 그림을 끼울 수 있습니다(머리말 「깊이 제한」).
        void draw(RenderPass& pass, uint32_t group = 0, HairSide side = HairSide::BOTH);

        /// 다발 번호와 깊이만(HairLines 가 씀). 색 타깃은 RGBA8_UNORM, 표본 1, 깊이 타깃이 있어야 함.
        void drawIds(RenderPass& pass, uint32_t group = 0);
        /// 자동 색을 채운 외곽선 색.
        static vec3 outlineColor(const HairView& view);

        /// 이 그리기가 받는 패스 배치 하나(색·깊이·표본 수)의 파이프라인들(색은 HairMaterial 의 것).
        struct Pipelines {
            TargetLayout layout;
            Pipeline limit, shell[HAIR_FORM_COUNT], shellSide[HAIR_FORM_COUNT], bandShell;   // 처음 쓸 때 만듦. shell 은 HairForm 마다
            bool limitMade = false, shellMade[HAIR_FORM_COUNT] = {};
        };

    private:
        void record(ComputePass& pass) override;
        void drawSimRan() override;
        /// 이번에 돈 머리들이 무엇이었나.
        struct Ran { bool moving = false, limited = false, hatted = false, pushed = false, covered = false; };   // hatted = 모자가 있음, pushed = 모자 말고도 있음
        Ran ran();

        struct Style {
            Array<vec4> packed;        // 원본(hair_data.glsl)
            uint32_t counts[4] = {};   // 다발, 가닥, 기준 가닥, 묶음
            uint32_t cell = 0;         // 원본 버퍼에서 처음 칸
            uint32_t clumpStep = 1;    // 다발 띠로 그릴 때 가닥을 몇 개마다 하나만 펴는가
            vec3 radii;
            float hairline[8] = {};
            float spacing = 0.0f;      // 가장 긴 기준 가닥의 고른 마디 사이
        };
        struct Cover {
            Array<vec4> packed;        // 비트들(hair_data.glsl 의 coverAt)
            uint32_t width = 0, height = 0, cell = 0;
            vec4 u, v;                 // 머리 좌표 → 0 ~ 1
        };
        /// 제한 하나를 머리 좌표로(hair_limit.glsl 의 HairLimit).
        struct LimitData { vec4 row[3], center; };
        struct Head {
            bool used = false;
            bool shown = false;             // 이번 commit 에 그림
            bool resetPending = false;
            bool dirty = false;             // 가닥 점을 다시 펴야 함
            uint32_t style = 0;
            uint32_t slot = NONE;           // 가닥 점 칸
            uint32_t strandStep = 1;        // 가닥을 몇 개마다 하나만 쓰는가
            uint32_t group = 0, order = 0;   // order = 이번 commit 에서 머티리얼과 꼴의 차례(머티리얼 × 4 + 결 × 2 + 꼴)
            bool grain = false;              // 다발 띠에 결을 넣는가(이번 commit)
            HairShape shape;
            HairMotion motion;
            HairLimit limits[MAX_LIMITS];
            uint32_t limitCount = 0;
            LimitData simLimits[MAX_LIMITS];     // 시뮬이 마지막으로 본 것과 그 수(0 이면 다음 프레임은 지금 자리에서 시작)
            uint32_t simLimitCount = 0;
            bool hatSettled = false, hatSettles = false;   // 모자 안의 마디가 simLimits[0] 으로 계산돼 있는가, 이번에 돌고 나면
            uint32_t covers[MAX_COVERS] = {};
            uint32_t coverCount = 0;
            bool judgePending = false;      // 덮개의 뒤를 다시 판정해야 함
            HairView view;
            vec3 position, simPosition;     // 지금 머리와, 시뮬이 마지막으로 본 머리
            quat rotation, simRotation;
            float pending = 0.0f;           // 아직 계산하지 않은 시간
            /// 시간을 단계로 나누는 박자. 머리가 멈춰 서는 자리는 단계의 길이에 따라 조금 다르므로, 프레임 시간의 흔들림이 단계의 길이로 가면 가만히 있는 머리도 떪.
            struct Pace {
                float frame = 0.0f;         // 한 번에 보내는 것으로 치는 시간
                float late = 0.0f;          // 받은 시간 - 보낸 시간
                uint32_t since = 0;         // late 가 0 을 지난 뒤의 횟수
                uint32_t steps = 0;
                float step = 0.0f;          // steps 를 정한 HairMotion::step
            } pace, nextPace;               // 지금까지, 올린 단계를 다 돌고 나서
            float windTime = 0.0f, nextWindTime = 0.0f;   // 지금까지, 올린 단계를 다 돌고 나서
        };
        /// 함께 그릴 머리들: 보기 버퍼에서 이어진 구간. 같은 id 라도 머티리얼과 꼴마다 하나.
        struct Group {
            HairMaterial* material = nullptr;
            uint32_t id = 0, first = 0, count = 0;
            HairForm form = HairForm::STRANDS;
            bool grain = false;
            uint32_t strands = 0, ties = 0, limits = 0;      // 머리 하나의 최댓값(strands = 가닥이나 다발의 띠)
            bool head = false, scalp = false, shell = false, strand = false, band = false, limit = false;
            float detail = 0.0f;                 // 마디 사이 길이 / 허용 길이, 타깃 높이 1 픽셀마다(가장 큰 머리의 것)
        };

        /// 쓰고 있는 머리면 그것, 아니면 알리고 nullptr.
        Head* at(uint32_t head, const char* what);
        bool pack(const HairGroom& groom, Style* out);
        void rest(Head* head);
        /// 머리 좌표의 점을 덮는 덮개들(비트).
        uint32_t coversOver(const Head& head, const vec3& point) const;
        /// 제한의 지금 자리를 머리 좌표로.
        static LimitData place(const Head& head, const HairLimit& limit);

        ShaderModule simShader, simHatShader, simLimitShader, simPushShader, centerShader, strandShader, strandLimitShader, strandCoverShader, clumpShader;
        // Limit 이 붙은 것은 이번에 도는 머리 가운데 하나라도 움직임 제한이 있을 때(폰은 안 쓰는 갈래도 비쌈). Hat 은 그 제한이 모두 모자 하나일 때.
        ComputePipeline simPipeline, simHatPipeline, simLimitPipeline, simPushPipeline, centerPipeline, strandPipeline, strandLimitPipeline, strandCoverPipeline, clumpPipeline;
        ShaderModule strandVertex, headVertex, bandVertex, limitVertex, limitFragment;
        ShaderModule strandShellVertex, bandShellVertex, shellFragment, shellSideFragment, strandIdVertex, bandIdVertex, idFragment;
        ShaderModule clumpVertex, clumpShellVertex, clumpIdVertex;
        HairMaterial plain, toon, paint, paintDry, debug;               // 엔진의 음영
        Array<Pipelines> pipelines;
        struct IdPipelines {
            TargetLayout layout;
            Pipeline strand, clump, band;
        };
        Array<IdPipelines> idPipelines;
        /// 가닥을 몇 마디마다 하나 그리는가.
        static uint32_t segmentStep(const Group& group, uint32_t height);
        /// 띠 하나의 정점 수. 다발 띠는 뿌리 쪽이 한 쌍 더(hair_clump_vert.glsl).
        static uint32_t ribbonVertices(const Group& group, uint32_t step);

        Array<Style> styles;
        Array<Cover> covers;
        Array<Head> heads;
        Array<uint32_t> slots;                        // 가닥 점 칸마다 쓰는 머리(NONE = 빔)
        Array<Group> groups;
        uint32_t reserved = 0;

        // 버퍼는 세트가 쥠(머리 값만 매 프레임 갱신).
        ShaderResourceSet sourceSet, headSet, simSet, simReadSet, pointSet;
        ShaderResourceSet drawSet, drawHeadSet, viewSet;   // 가닥 점 + 원본, 원본만(머리 바탕), 보기
        StorageBuffer sourceBuffer, pointBuffer, headBuffer;
        Texture viewTexture;
        uint32_t headCapacity = 0;                    // headBuffer 의 머리 수
        uint32_t simCapacity = 0, simCells = 0;       // 상태 버퍼의 머리 수, 머리 하나의 칸 수
        uint32_t pointCapacity = 0, pointCells = 0;   // 가닥 점 버퍼의 칸
        uint32_t viewCapacity = 0;                    // viewTexture 의 머리 수
        bool sourceDirty = false;
        UniquePtr<HairDrawSim> drawSim;               // 그리기로 돌 때만
        bool drawSimWanted = false, ready = false;

        // commit 이 정하고 record 가 도는 것.
        Array<uint32_t> running;                      // 머리 번호. 앞의 builds 개는 가닥도 폄
        uint32_t builds = 0, buildStrands = 0, buildClumps = 0;
        bool committed = false;
    };
}

#endif
