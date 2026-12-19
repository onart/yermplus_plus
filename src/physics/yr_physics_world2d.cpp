#include "yr_physics_world2d_box2d.h"

#include "../core/yr_log.h"

#include <cmath>

namespace yr {

    namespace {
        float lengthUnits = 32.0f;      // 픽셀/미터(spec-52 축 5 기본)
        bool lengthUnitsLocked = false; // 첫 월드 뒤 true
    }

    bool PhysicsWorld2D::setPixelsPerMeter(float pixelsPerMeter) {
        if(lengthUnitsLocked) {
            LOGWITH("[physics2d] setPixelsPerMeter after the first world is ignored:", pixelsPerMeter);
            return false;
        }
        if(!std::isfinite(pixelsPerMeter) || pixelsPerMeter <= 0.0f) {
            LOGWITH("[physics2d] setPixelsPerMeter needs a positive finite value:", pixelsPerMeter);
            return false;
        }
        lengthUnits = pixelsPerMeter;
        return true;
    }

    float PhysicsWorld2D::pixelsPerMeter() { return lengthUnits; }

    void PhysicsWorld2D::applyLengthUnits() {
        if(lengthUnitsLocked) return;
        b2SetLengthUnitsPerMeter(lengthUnits);
        lengthUnitsLocked = true;
    }

}
