#ifndef YR_TEXTURE_TABLE_SLOTS_H_
#define YR_TEXTURE_TABLE_SLOTS_H_

// 자원 표(TextureTable, spec-34 IBc)의 칸 번호 내주기·지연 돌려받기. 표를 구현하는 백엔드(Vulkan·D3D12)가 표 객체 안에 둡니다.
// 백엔드와 무관한 셈이라 여기 두고 단위 시험(tests/unit/tableslots)이 따로 봅니다. 엔진 내부용입니다.
//
// 비운 칸은 바로 빈 칸이 되지 않습니다. 비울 때의 표시(stamp — 백엔드의 제출 번호: 그때까지 표를 쓴 마지막 제출)를 달고 기다리다가, 그 번호가
// 끝났다고 reclaim 이 들으면 빈 칸으로 돌립니다(GPU 가 아직 읽는 기록 번호가 새 텍스처를 가리키지 않게 — yr_gfx_resource.h 자원 표 절).
// 내주는 순서: 처음에는 0, 1, 2, … 이고, 돌려받은 칸은 나중에 돌려받은 것부터 다시 내줍니다.

#include <cstdint>

#include "yr_array.h"
#include "yr_pair.h"

namespace yr {
    namespace detail {

        class TextureTableSlots {
        public:
            static constexpr uint32_t NONE = UINT32_MAX;

            /// 칸 count 개, 모두 빈 칸.
            void init(uint32_t count) {
                used_.assign(count, 0);
                free_.clear();
                pending_.clear();
                for(uint32_t i = count; i > 0; --i) free_.pushBack(i - 1);
            }

            uint32_t count() const { return static_cast<uint32_t>(used_.size()); }
            /// 쓰는 칸인가(add 로 내주었고 아직 비우지 않음). 칸 수 밖이면 거짓.
            bool used(uint32_t slot) const { return slot < used_.size() && used_[slot] != 0; }
            /// 비웠지만 아직 돌려받지 못한 칸 수.
            uint32_t pendingCount() const { return static_cast<uint32_t>(pending_.size()); }
            /// 지금 내줄 수 있는 빈 칸 수.
            uint32_t freeCount() const { return static_cast<uint32_t>(free_.size()); }

            /// 빈 칸 하나를 쓰는 칸으로. 없으면 NONE.
            uint32_t acquire() {
                if(free_.empty()) return NONE;
                const uint32_t slot = free_.back();
                free_.popBack();
                used_[slot] = 1;
                return slot;
            }

            /// 쓰는 칸을 비웁니다. stamp 가 끝나면(reclaim) 빈 칸이 됩니다. 쓰는 칸이 아니면 거짓(아무것도 안 함).
            bool release(uint32_t slot, uint64_t stamp) {
                if(!used(slot)) return false;
                used_[slot] = 0;
                pending_.pushBack({ slot, stamp });
                return true;
            }

            /// completed 이하 표시의 비운 칸을 빈 칸으로 돌립니다(백엔드의 끝난 번호 — 단조 증가). 돌린 칸 수.
            uint32_t reclaim(uint64_t completed) {
                uint32_t n = 0;
                for(size_t i = 0; i < pending_.size();) {
                    if(pending_[i].second <= completed) {
                        free_.pushBack(pending_[i].first);
                        pending_.erase(pending_.begin() + static_cast<ptrdiff_t>(i));
                        ++n;
                    }
                    else ++i;
                }
                return n;
            }

        private:
            Array<uint8_t> used_;
            Array<uint32_t> free_;                      // 위가 다음에 내줄 칸
            Array<Pair<uint32_t, uint64_t>> pending_;   // (칸, 표시), 비운 순서
        };
    }
}

#endif
