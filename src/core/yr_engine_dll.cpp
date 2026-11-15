#include "yr_engine_dll.h"

// 엔진 DLL 의 이름 표(spec-17 T5). 정적 꼴에서는 비어 있습니다.
#if defined(YR_ENGINE_DLL)

#include <memory>
#include <mutex>

#include "yr_map.h"
#include "yr_string.h"

namespace yr {

    namespace detail {
        // 로그 받는 쪽·디버그 알림 상태는 yr_log.cpp 에 한 벌(정적·동적 꼴 모두)

        namespace {
            /// 첫 쓰임에 만듦(다른 모듈·이 DLL 의 정적 초기화 차례와 무관하게).
            struct Table {
                std::mutex mutex;
                Map<String, std::unique_ptr<char>> ids;
                Map<String, std::unique_ptr<void*>> slots;
            };
            Table& table() {
                static Table* t = new Table;   // 끝까지 둠(내리는 모듈의 정적 소멸이 찾을 수 있게)
                return *t;
            }
        }

        size_t sharedTypeId(const char* name) {
            Table& t = table();
            std::lock_guard<std::mutex> lock(t.mutex);
            std::unique_ptr<char>& v = t.ids[StringView(name ? name : "")];
            if (!v) { v = std::make_unique<char>(0); }
            return reinterpret_cast<size_t>(v.get());
        }

        void** sharedSlot(const char* name) {
            Table& t = table();
            std::lock_guard<std::mutex> lock(t.mutex);
            std::unique_ptr<void*>& v = t.slots[StringView(name ? name : "")];
            if (!v) { v = std::make_unique<void*>(nullptr); }
            return v.get();
        }
    }
}

#endif
