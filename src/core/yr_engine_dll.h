#ifndef YR_ENGINE_DLL_H_
#define YR_ENGINE_DLL_H_

// 엔진 DLL(동적 꼴, spec-17 T5 — CMake 선택 YERM_ENGINE_DLL, Windows PC 개발만). 정적 꼴(기본·android·웹)에서는 아래가 모두 비어
// 결과물·비용이 그대로입니다.
//
//   YR_ENGINE_DLL    동적 꼴 전체에 붙는 정의(엔진 DLL·툴·호스트·게임 DLL).
//   YR_ENGINE_BUILD  엔진 DLL 을 짓는 쪽에만.
//   YR_ENGINE_DATA   엔진이 내보내는 전역 데이터의 표식(엔진 쪽 dllexport, 쓰는 쪽 dllimport, 정적 꼴 빈 것). 함수는 CMake 의
//                    WINDOWS_EXPORT_ALL_SYMBOLS 로 내보내므로 표식이 없습니다.
//   YR_ENGINE_ABI    엔진 판 번호. 엔진 헤더(레이아웃·템플릿)가 바뀌면 올립니다. 게임 DLL 의 디딤(yrGameEntry)이 지은 때의 판을
//                    돌려주고 툴이 견줍니다(다르면 올리지 않음).
//   YR_ENGINE_MODULES  켠 모듈의 비트(최상위 CMake 의 모듈 옵션, spec-61). 게임 DLL 과 툴의 엔진이 다르면 올리지 않습니다.
//
// 모듈마다 한 벌 생기는 템플릿 정적(typeId·애셋 로더 열쇠·컴포넌트 Manager·셀 풀 — 함수 지역 static 과 static inline 멤버)은 동적 꼴에서
// 엔진이 내보내는 이름 표에서 모듈마다 첫 호출 한 번 찾아 지역에 둡니다(뒤로는 지금과 같은 읽기). 이름은 typeid(T).name() 입니다.
//   sharedTypeId(이름)  이름마다 하나인 값(엔진이 든 바이트 하나의 주소 — 0 이 아님).
//   sharedSlot(이름)    이름마다 하나인 포인터 칸(처음엔 nullptr). 주소를 쓰는 곳(Manager 하나·셀 풀 하나)이 엔진 쪽 객체를 둡니다.

#include <cstddef>
#include <cstdint>

#if defined(YR_ENGINE_DLL)
#   if defined(YR_ENGINE_BUILD)
#       define YR_ENGINE_DATA __declspec(dllexport)
#   else
#       define YR_ENGINE_DATA __declspec(dllimport)
#   endif
#else
#   define YR_ENGINE_DATA
#endif

#define YR_ENGINE_ABI 2

#if defined(YR_GLTF_IMPORT)
#   define YR_ENGINE_MODULE_GLTF_IMPORT 1u
#else
#   define YR_ENGINE_MODULE_GLTF_IMPORT 0u
#endif
#if defined(YR_PHYSICS2D)
#   define YR_ENGINE_MODULE_PHYSICS2D 2u
#else
#   define YR_ENGINE_MODULE_PHYSICS2D 0u
#endif
#if defined(YR_PHYSICS3D)
#   define YR_ENGINE_MODULE_PHYSICS3D 4u
#else
#   define YR_ENGINE_MODULE_PHYSICS3D 0u
#endif
#if defined(YR_TEXTURE_TRANSCODE)
#   define YR_ENGINE_MODULE_TEXTURE_TRANSCODE 8u
#else
#   define YR_ENGINE_MODULE_TEXTURE_TRANSCODE 0u
#endif
#if defined(YR_AUDIO)
#   define YR_ENGINE_MODULE_AUDIO 16u
#else
#   define YR_ENGINE_MODULE_AUDIO 0u
#endif
#if defined(YR_LIGHT2D)
#   define YR_ENGINE_MODULE_LIGHT2D 32u
#else
#   define YR_ENGINE_MODULE_LIGHT2D 0u
#endif
#if defined(YR_LIGHT3D_ADVANCED)
#   define YR_ENGINE_MODULE_LIGHT3D_ADVANCED 64u
#else
#   define YR_ENGINE_MODULE_LIGHT3D_ADVANCED 0u
#endif
#if defined(YR_SCRIPT_RUNTIME)
#   define YR_ENGINE_MODULE_SCRIPT_RUNTIME 128u
#else
#   define YR_ENGINE_MODULE_SCRIPT_RUNTIME 0u
#endif
#if defined(YR_EFFECT)
#   define YR_ENGINE_MODULE_EFFECT 256u
#else
#   define YR_ENGINE_MODULE_EFFECT 0u
#endif
#if defined(YR_VOICE)
#   define YR_ENGINE_MODULE_VOICE 512u
#else
#   define YR_ENGINE_MODULE_VOICE 0u
#endif
#if defined(YR_HAIR)
#   define YR_ENGINE_MODULE_HAIR 1024u
#else
#   define YR_ENGINE_MODULE_HAIR 0u
#endif
#define YR_ENGINE_MODULES (YR_ENGINE_MODULE_GLTF_IMPORT | YR_ENGINE_MODULE_PHYSICS2D | YR_ENGINE_MODULE_PHYSICS3D | \
                           YR_ENGINE_MODULE_TEXTURE_TRANSCODE | YR_ENGINE_MODULE_AUDIO | YR_ENGINE_MODULE_LIGHT2D | \
                           YR_ENGINE_MODULE_LIGHT3D_ADVANCED | YR_ENGINE_MODULE_SCRIPT_RUNTIME | YR_ENGINE_MODULE_EFFECT | \
                           YR_ENGINE_MODULE_VOICE | YR_ENGINE_MODULE_HAIR)

namespace yr {
    class StageRegistry;

    /// 게임 DLL 의 들머리(yrGameEntry 가 돌려줌 — yr_add_game_dll 이 붙임).
    struct GameEntry {
        /// 게임 DLL 을 지은 엔진 판(YR_ENGINE_ABI).
        uint32_t abi;
        /// 게임 DLL 을 지은 엔진의 켠 모듈(YR_ENGINE_MODULES).
        uint32_t modules;
        /// 게임 부품 등록 함수(yr::game::registerParts).
        void (*registerParts)(StageRegistry& registry);
    };

#if defined(YR_ENGINE_DLL)
    namespace detail {
        /// 이름마다 하나인 값. 아무 스레드에서나 됩니다(잠금).
        size_t sharedTypeId(const char* name);
        /// 이름마다 하나인 포인터 칸(엔진이 끝까지 듦). 아무 스레드에서나 됩니다(잠금 — 칸 안의 값은 부르는 쪽이 맡음).
        void** sharedSlot(const char* name);
        /// 내릴 모듈(게임 DLL)의 코드 범위 [begin, begin + bytes) 를 가리키는 엔진 쪽 함수 포인터를 지웁니다(지금은 셀 풀 트림 목록 —
        /// yr_generic_update.cpp). FreeLibrary 바로 앞, 그 모듈이 만든 엔티티·Manager 가 수거된 뒤(장 닫기 → 한 프레임)에 tick 스레드에서.
        void forgetModuleCode(const void* begin, size_t bytes);
    }
#endif
}

#endif // YR_ENGINE_DLL_H_
