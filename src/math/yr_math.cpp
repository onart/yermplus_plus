#include "yr_math.h"

#include <ostream>

namespace yr {

    void vec2::_repr(std::ostream& os) const { os << '[' << x << ' ' << y << ']'; }
    void vec3::_repr(std::ostream& os) const { os << '[' << x << ' ' << y << ' ' << z << ']'; }
    void vec4::_repr(std::ostream& os) const { os << '[' << x << ' ' << y << ' ' << z << ' ' << w << ']'; }
}
