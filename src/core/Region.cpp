#include "fv/core/Region.h"

#include <algorithm>
#include <utility>

namespace fv {

Region Region::pixelRect(std::string name, long long x0, long long x1, long long y0, long long y1) {
    Region r;
    r.name = std::move(name);
    r.xMin = static_cast<double>(std::min(x0, x1)) - 0.5;
    r.xMax = static_cast<double>(std::max(x0, x1)) + 0.5;
    r.yMin = static_cast<double>(std::min(y0, y1)) - 0.5;
    r.yMax = static_cast<double>(std::max(y0, y1)) + 0.5;
    return r;
}

} // namespace fv
