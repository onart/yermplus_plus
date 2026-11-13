#include "yr_window_mode.h"
#include "yr_gui.h"

#include <cstdint>

namespace yr {

    int Window::pickMonitor(const MonitorInfo* list, size_t count, int x, int y, int width, int height){
        int best = -1;
        int64_t bestArea = 0;
        const int64_t l = x, t = y, r = int64_t(x) + width, b = int64_t(y) + height;
        for(size_t i = 0; i < count; ++i){
            const MonitorInfo& m = list[i];
            const int64_t ml = m.x, mt = m.y, mr = int64_t(m.x) + m.width, mb = int64_t(m.y) + m.height;
            const int64_t w = (r < mr ? r : mr) - (l > ml ? l : ml);
            const int64_t h = (b < mb ? b : mb) - (t > mt ? t : mt);
            if(w <= 0 || h <= 0) continue;
            const int64_t area = w * h;
            if(area > bestArea){
                bestArea = area;
                best = int(i);
            }
        }
        return best;
    }

    namespace detail {
        bool FullscreenRestore::enter(const Placement& current){
            if(on) return false;
            saved = current;
            on = true;
            return true;
        }

        bool FullscreenRestore::exit(Placement* restore){
            if(!on) return false;
            *restore = saved;
            on = false;
            return true;
        }
    }
}
