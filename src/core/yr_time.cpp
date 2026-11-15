#include "yr_time.h"

#include <chrono>

namespace yr {

    TimePoint TimePoint::now() noexcept {
        const auto t = std::chrono::steady_clock::now().time_since_epoch();
        return sinceEpoch(Duration::ns(int64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(t).count())));
    }

}
