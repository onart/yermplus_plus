#ifndef YR_TOOL_STAGE_H_
#define YR_TOOL_STAGE_H_

// 툴이 편집하는 장 하나(spec-17 T2). 놓인 장이 정본이고(축 3), 저장은 Stage::write 입니다.
//
// 등록표: 빌트인(StageSceneContext, 머티리얼 형식 LitMaterial — P8, 그 뒤 2D 빌트인 StageScene2DContext — spec-53 J2D-3)을 먼저 넣고, 편집 표식을 켠 뒤(축 6-3) 게임 등록 함수를 부릅니다
// (정적 꼴은 툴 exe 에 링크된 yr::game::registerParts, 동적 꼴 T5 는 올린 게임 DLL 의 것 — yr_tool_game.h. 게임 DLL 을 바꿀 때는
// resetParts 가 장을 닫고 등록표를 새로 짓습니다).
// 애셋: 프로젝트 assets/ 아래 *.yrpack 을 모두 붙여 메시·모델·머티리얼·텍스처를 읽고, 편집하는 장과 품은 장은 assets/ 의 .yrstage
// 낱개 파일을 직접 읽어 잇습니다(사용자 2026-11-13 — 게임에 반영하려면 사용자가 팩을 다시 굽습니다).
// 저널(T6 — yr_tool_journal.h): 열기 = 바탕 + 저널 다시 하기(다시 한 줄은 되돌리기 기록에 — 바탕까지 되돌림, 저장 지점 = 끝), 저장 = 저널에
// 이어 붙이기, 정리(consolidate) = 지금 장을 바탕에 다시 쓰고 저널 지움. 바탕에 번호 없는 노드가 있었거나 바탕이 없으면(새 장) 첫 저장은
// 바탕을 통째로 씁니다(저널 줄이 쓰는 번호를 바탕에 박음). 저널을 쓸 수 없으면(바탕 해시 어긋남·줄 실패·틀린 머리) 저널은 건드리지 않고
// 저장은 바탕을 통째로 씁니다(저널은 사람이 정리하거나 지움).
// 노드 번호(P1): 열 때 번호 없는 노드와 겹치는 번호(뒤의 것)에 무작위 64 비트를 매기고, 저장 때 씁니다. 품은 장의 안쪽 노드는 그 파일의
// 번호를 쓰고, 없으면 이번에만 매깁니다(저장하지 않음).

#include <cstdint>
#include "../../src/core/yr_unique_ptr.h"
#include <random>
#include "../../src/core/yr_array.h"
#include "../../src/core/yr_map.h"
#include "../../src/core/yr_string.h"

#include "yr_tool_command.h"
#include "yr_tool_game.h"
#include "../../src/core/yr_stage.h"
#include "../../src/scene/yr_stage_scene.h"

/// 게임의 부품 등록 함수(정적 꼴은 링크로, 동적 꼴 T5 는 같은 이름을 내보냄). 게임이 없는 툴은 빈 판(yr_tool_nogame.cpp).
/// registerHardParts 는 굽는 스크립트 부품의 등록(spec-37 JIa — tools/yr_scripting 이 만듦, 스크립트가 없으면 빈 판). registerParts 뒤에 부릅니다.
namespace yr {
    class SpritePipeline;
    class StageScene2DContext;
}

namespace yr::game {
    void registerParts(StageRegistry& registry);
    void registerHardParts(StageRegistry& registry);
}

namespace yr::tool {

    class StageDoc {
    public:
        StageDoc();
        ~StageDoc();
        StageDoc(const StageDoc&) = delete;
        StageDoc& operator=(const StageDoc&) = delete;

        /// 등록표를 짓습니다(빌트인 → 편집 표식 → 게임 등록). scene 은 빌트인이 놓일 씬, scene2d·sprite 는 2D 빌트인이 놓일 씬과
        /// 그 머티리얼 파이프라인(sprite 가 nullptr 이면 2D 머티리얼을 만들지 않음), assets 는 애셋 칸을 받을 관리자입니다
        /// (모두 이 문서보다 오래 삶). parts 는 게임 등록 함수(없으면 nullptr — 빌트인만), editing 이 거짓이면 편집 표식 없이(게임을
        /// 띄우는 호스트 — 부품의 update·onReady 가 돎).
        bool create(Scene3D<>* scene, Scene2D<>* scene2d, const SpritePipeline* sprite, AssetManager* assets, GameParts parts,
                    bool editing = true);
        /// 장을 닫고(기록 버림 — 기록에 옛 게임 부품의 값이 들어 있음) 등록표를 새로 짓습니다(빌트인 → 표식 → parts). 게임 DLL 을 내리기
        /// 전에는 nullptr 로(옛 DLL 을 가리키는 등록이 남지 않게), 올린 뒤 새 함수로 부릅니다(spec-17 T5 P4). 실패면 false.
        bool resetParts(GameParts parts);

        /// 프로젝트의 assets 폴더를 씁니다. 그 아래 *.yrpack 을 붙입니다(같은 경로는 프로그램 동안 한 번 — 팩은 떼지 않음).
        void setAssetsDir(const String& assetsDir);
        const String& assetsDir() const noexcept { return assets_; }
        /// 붙인 팩 파일(절대 경로, 붙인 순 — 고쳐 쓰기가 다시 붙임, spec-17 T4).
        const Array<String>& packs() const noexcept { return attached_; }
        /// assets 아래 파일(상대 경로, '/' 구분, 이름 순). extension 이 있으면 그 끝만(.yrpack 은 늘 뺌).
        Array<String> listFiles(const char* extension) const;

        /// assets 아래 장 파일을 엽니다(있던 장과 기록은 버림). 실패면 error 에 까닭.
        bool open(const String& path, String* error);
        /// 빈 장을 새로 만들어 엽니다(파일은 저장할 때 생김). 이미 파일이 있으면 그것을 엽니다.
        bool openNew(const String& path, String* error);
        /// 지금 장을 그 파일에 씁니다(임시 파일에 쓰고 바꿈). 기록의 저장 지점을 둡니다.
        bool save(String* error);
        /// 정리(T6 P5): 저장 안 한 변경이 있으면 먼저 저장(저널에 붙임)하고, 지금 장을 바탕에 다시 쓴 뒤(임시 파일 → 바꿈) 저널을
        /// 지웁니다. 되돌리기 기록은 그대로(저장 지점·저널 끝만 지금 자리로).
        bool consolidate(String* error);
        /// 저널 줄 수(정리 안 된 것 — 다시 한 줄 + 붙인 줄, 쓸 수 없는 저널이면 그 파일의 온전한 줄 수).
        uint32_t journalLines() const noexcept { return journalLines_; }
        /// 저널이 이 장의 저장 길인지(거짓이면 저장은 바탕을 통째로 씀).
        bool journalUsable() const noexcept { return journalUsable_; }
        /// 바탕 장 파일 내용의 해시(열 때·바탕을 쓸 때).
        uint64_t baseHash() const noexcept { return baseHash_; }
        /// 저널 파일 경로(절대).
        String journalPath() const;
        /// 알릴 글(저널 — 틀린 머리·어긋남·줄 실패·깨진 꼬리·막힘·남이 붙임)을 꺼냅니다(꺼내면 비움).
        String takeNotice() {
            String n = std::move(notice_);
            notice_ = String();
            return n;
        }
        /// 바뀜 신호(12-3a)로 다시 읽기: 바탕이 newBase 로 바뀌었으면(남이 정리) 저널 상태를 비우고 바탕 해시를 바꿈.
        void rebase(uint64_t newBase);
        /// 바뀜 신호로 다시 읽기: 저널에서 내가 아는 끝 뒤의 줄(남이 붙인 것)을 읽습니다. 읽고 나면 그 끝까지 안 것으로 둡니다(줄은
        /// 부르는 쪽이 하기). 저널을 쓸 수 없거나 머리가 다르면 false.
        bool journalTail(Array<String>* lines);
        bool isOpen() const noexcept { return open_; }
        const String& path() const noexcept { return path_; }

        Stage& stage() noexcept { return stage_; }
        const StageRegistry& registry() const noexcept { return registry_; }
        /// 등록표에 더 올릴 때(해석 단위 — ScriptRuntime 이 부품을 등록, spec-51 JR6d). 장을 열기 전에.
        StageRegistry& registry() noexcept { return registry_; }
        AssetManager* assets() noexcept { return manager_; }
        History& history() noexcept { return history_; }

        /// 장 파일 글(조각)을 해석하고 품은 장을 assets 의 낱개 파일에서 읽어 잇습니다(품은 장의 품기도). 실패면 error.
        bool parseBound(StringView text, StageRecord* out, String* error);
        /// 장 안에서 쓰이지 않은 새 번호.
        uint64_t freshId();
        /// 놓인 노드의 번호를 고칩니다: 없거나(0) 같은 범위에서 겹치는 것(뒤의 것)에 새 번호. 맨 위 기록의 노드를 고친 수를 돌려줌
        /// (겹침은 알림). 품은 장의 안쪽 노드는 품은 노드 안 경로로 정해진 번호(다시 놓아도 같음)이고, 구조를 바꾼 명령 뒤에 다시 부릅니다.
        uint32_t assignIds();

    private:
        UniquePtr<StageSceneContext> context_;
        UniquePtr<StageScene2DContext> context2d_;
        Scene3D<>* scene_ = nullptr;
        Scene2D<>* scene2d_ = nullptr;
        const SpritePipeline* sprite_ = nullptr;
        bool editing_ = true;
        StageRegistry registry_;
        Stage stage_;
        History history_;
        AssetManager* manager_ = nullptr;
        String assets_;
        String path_;
        bool open_ = false;
        std::mt19937_64 random_;
        /// 품은 장 기록(경로 → 기록). 장을 열 때 비움(파일이 바뀌었을 수 있음).
        Map<String, AssetRef<StageRecord>> embedded_;
        /// 붙인 팩 경로(같은 것은 다시 붙이지 않음).
        Array<String> attached_;
        // ---- 저널(T6) ----
        uint64_t baseHash_ = 0;
        /// 저널 파일의 온전한 줄 끝까지 바이트와 파일 크기(깨진 꼬리 포함 — 붙일 때 이 크기인지 봄).
        uint64_t journalBytes_ = 0, journalSize_ = 0;
        uint32_t journalLines_ = 0;
        bool journalUsable_ = true;
        /// 첫 저장은 바탕을 통째로(바탕에 번호 없는 노드가 있었음·바탕이 없음).
        bool needBase_ = false;
        String notice_;
    };
}

#endif // YR_TOOL_STAGE_H_
