#include "fv/core/Region.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace fv {

const char* lineStyleName(LineStyle style) {
    switch (style) {
    case LineStyle::Default: return "default";
    case LineStyle::Solid: return "solid";
    case LineStyle::Dashed: return "dashed";
    case LineStyle::Dotted: return "dotted";
    case LineStyle::DashDot: return "dash-dot";
    }
    return "default";
}

std::optional<LineStyle> parseLineStyle(std::string_view name) {
    std::string n;
    for (char c : name)
        if (c != '-' && c != '_' && c != ' ') n += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (n.empty() || n == "default") return LineStyle::Default;
    if (n == "solid") return LineStyle::Solid;
    if (n == "dashed" || n == "dash") return LineStyle::Dashed;
    if (n == "dotted" || n == "dot") return LineStyle::Dotted;
    if (n == "dashdot") return LineStyle::DashDot;
    return std::nullopt;
}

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
