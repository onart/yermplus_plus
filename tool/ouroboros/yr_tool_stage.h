#ifndef YR_TOOL_STAGE_H_
#define YR_TOOL_STAGE_H_

// 툴이 편집하는 장 하나(spec-17 T2). 놓인 장이 정본이고(축 3), 저장은 Stage::write 입니다.
//
// 등록표: 빌트인(StageSceneContext, 머티리얼 형식 LitMaterial — P8)을 먼저 넣고, 편집 표식을 켠 뒤(축 6-3) 게임 등록 함수를 부릅니다
// (정적 꼴은 툴 exe 에 링크된 yr::game::registerParts, 동적 꼴 T5 는 올린 게임 DLL 의 것 — yr_tool_game.h. 게임 DLL 을 바꿀 때는
// resetParts 가 장을 닫고 등록표를 새로 짓습니다).
// 애셋: 프로젝트 assets/ 아래 *.yrpack 을 모두 붙여 메시·모델·머티리얼·텍스처를 읽고, 편집하는 장과 품은 장은 assets/ 의 .yrstage
// 낱개 파일을 직접 읽어 잇습니다(사용자 2026-11-13 — 게임에 반영하려면 사용자가 팩을 다시 굽습니다).
// 노드 번호(P1): 열 때 번호 없는 노드와 겹치는 번호(뒤의 것)에 무작위 64 비트를 매기고, 저장 때 씁니다. 품은 장의 안쪽 노드는 그 파일의
// 번호를 쓰고, 없으면 이번에만 매깁니다(저장하지 않음).

#include <cstdint>
#include <map>
#include <memory>
#include <random>
#include <string>
#include "../../src/core/yr_array.h"

#include "yr_tool_command.h"
#include "yr_tool_game.h"
#include "../../src/core/yr_stage.h"
#include "../../src/scene/yr_stage_scene.h"

/// 게임의 부품 등록 함수(정적 꼴은 링크로, 동적 꼴 T5 는 같은 이름을 내보냄). 게임이 없는 툴은 빈 판(yr_tool_nogame.cpp).
namespace yr::game {
    void registerParts(StageRegistry& registry);
}

namespace yr::tool {

    class StageDoc {
    public:
        StageDoc();
        ~StageDoc();
        StageDoc(const StageDoc&) = delete;
        StageDoc& operator=(const StageDoc&) = delete;

        /// 등록표를 짓습니다(빌트인 → 편집 표식 → 게임 등록). scene 은 빌트인이 놓일 씬, assets 는 애셋 칸을 받을 관리자입니다
        /// (둘 다 이 문서보다 오래 삶). parts 는 게임 등록 함수(없으면 nullptr — 빌트인만), editing 이 거짓이면 편집 표식 없이(게임을
        /// 띄우는 호스트 — 부품의 update·onReady 가 돎).
        bool create(Scene3D<>* scene, AssetManager* assets, GameParts parts, bool editing = true);
        /// 장을 닫고(기록 버림 — 기록에 옛 게임 부품의 값이 들어 있음) 등록표를 새로 짓습니다(빌트인 → 표식 → parts). 게임 DLL 을 내리기
        /// 전에는 nullptr 로(옛 DLL 을 가리키는 등록이 남지 않게), 올린 뒤 새 함수로 부릅니다(spec-17 T5 P4). 실패면 false.
        bool resetParts(GameParts parts);

        /// 프로젝트의 assets 폴더를 씁니다. 그 아래 *.yrpack 을 붙입니다(같은 경로는 프로그램 동안 한 번 — 팩은 떼지 않음).
        void setAssetsDir(const std::string& assetsDir);
        const std::string& assetsDir() const noexcept { return assets_; }
        /// 붙인 팩 파일(절대 경로, 붙인 순 — 고쳐 쓰기가 다시 붙임, spec-17 T4).
        const Array<std::string>& packs() const noexcept { return attached_; }
        /// assets 아래 파일(상대 경로, '/' 구분, 이름 순). extension 이 있으면 그 끝만(.yrpack 은 늘 뺌).
        Array<std::string> listFiles(const char* extension) const;

        /// assets 아래 장 파일을 엽니다(있던 장과 기록은 버림). 실패면 error 에 까닭.
        bool open(const std::string& path, std::string* error);
        /// 빈 장을 새로 만들어 엽니다(파일은 저장할 때 생김). 이미 파일이 있으면 그것을 엽니다.
        bool openNew(const std::string& path, std::string* error);
        /// 지금 장을 그 파일에 씁니다(임시 파일에 쓰고 바꿈). 기록의 저장 지점을 둡니다.
        bool save(std::string* error);
        bool isOpen() const noexcept { return open_; }
        const std::string& path() const noexcept { return path_; }

        Stage& stage() noexcept { return stage_; }
        const StageRegistry& registry() const noexcept { return registry_; }
        AssetManager* assets() noexcept { return manager_; }
        History& history() noexcept { return history_; }

        /// 장 파일 글(조각)을 해석하고 품은 장을 assets 의 낱개 파일에서 읽어 잇습니다(품은 장의 품기도). 실패면 error.
        bool parseBound(const std::string& text, StageRecord* out, std::string* error);
        /// 장 안에서 쓰이지 않은 새 번호.
        uint64_t freshId();
        /// 놓인 노드의 번호를 고칩니다: 없거나(0) 같은 범위에서 겹치는 것(뒤의 것)에 새 번호. 맨 위 기록의 노드를 고친 수를 돌려줌
        /// (겹침은 알림). 품은 장의 안쪽 노드는 품은 노드 안 경로로 정해진 번호(다시 놓아도 같음)이고, 구조를 바꾼 명령 뒤에 다시 부릅니다.
        uint32_t assignIds();

    private:
        std::unique_ptr<StageSceneContext> context_;
        Scene3D<>* scene_ = nullptr;
        bool editing_ = true;
        StageRegistry registry_;
        Stage stage_;
        History history_;
        AssetManager* manager_ = nullptr;
        std::string assets_;
        std::string path_;
        bool open_ = false;
        std::mt19937_64 random_;
        /// 품은 장 기록(경로 → 기록). 장을 열 때 비움(파일이 바뀌었을 수 있음).
        std::map<std::string, AssetRef<StageRecord>> embedded_;
        /// 붙인 팩 경로(같은 것은 다시 붙이지 않음).
        Array<std::string> attached_;
    };
}

#endif // YR_TOOL_STAGE_H_
