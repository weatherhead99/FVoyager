#include "fv/core/Ds9Regions.h"

#include "ParseNumber.h"
#include "fv/core/Metadata.h"
#include "fv/core/Wcs.h"
#include "fv/core/World.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <locale>
#include <map>
#include <sstream>
#include <tuple>
#include <utility>

namespace fv {

namespace {

constexpr double kDegree = 3.14159265358979323846 / 180.0;

std::string lower(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

/// A whole decimal number; a leading '+' is allowed.
bool parseNumber(std::string_view s, double& out) {
    s = trim(s);
    if (!s.empty() && s.front() == '+') s.remove_prefix(1);
    return detail::parseDouble(s, out) && std::isfinite(out);
}

bool isOpen(char c) { return c == '{' || c == '"' || c == '\'' || c == '('; }
char closerOf(char c) { return c == '{' ? '}' : c == '(' ? ')' : c; }

/// Index of the first `wanted` outside braces, quotes and parentheses, or
/// npos. Inside parentheses quotes do not group: there " and ' are ds9's
/// arcseconds and arcminutes.
std::size_t findOutside(std::string_view s, char wanted, std::size_t from = 0) {
    std::vector<char> stack;
    for (std::size_t i = from; i < s.size(); ++i) {
        const char c = s[i];
        if (!stack.empty()) {
            if (c == stack.back()) stack.pop_back();
            else if (stack.back() == ')' && (c == '{' || c == '(')) stack.push_back(closerOf(c));
            continue;
        }
        if (c == wanted) return i;
        if (isOpen(c)) stack.push_back(closerOf(c));
    }
    return std::string_view::npos;
}

/// The ')' closing the '(' at `open` (braces inside skipped), or npos.
std::size_t matchingParenthesis(std::string_view s, std::size_t open) {
    int depth = 0;
    for (std::size_t i = open; i < s.size(); ++i) {
        if (s[i] == '{') {
            const std::size_t end = s.find('}', i + 1);
            if (end == std::string_view::npos) return std::string_view::npos;
            i = end;
        } else if (s[i] == '(') {
            ++depth;
        } else if (s[i] == ')' && --depth == 0) {
            return i;
        }
    }
    return std::string_view::npos;
}

std::vector<std::string_view> splitOutside(std::string_view s, char separator) {
    std::vector<std::string_view> out;
    std::size_t start = 0;
    for (;;) {
        const std::size_t at = findOutside(s, separator, start);
        out.push_back(s.substr(start, at == std::string_view::npos ? std::string_view::npos : at - start));
        if (at == std::string_view::npos) return out;
        start = at + 1;
    }
}

/// Words separated by whitespace (and, if `commas`, commas), keeping {...}
/// whole, and "..." and '...' when they start a word (10" is a size).
std::vector<std::string_view> words(std::string_view s, bool commas) {
    std::vector<std::string_view> out;
    std::size_t i = 0;
    const auto separator = [&](char c) { return std::isspace(static_cast<unsigned char>(c)) || (commas && c == ','); };
    while (i < s.size()) {
        while (i < s.size() && separator(s[i])) ++i;
        if (i >= s.size()) break;
        const std::size_t start = i;
        while (i < s.size() && !separator(s[i])) {
            if (s[i] == '{' || ((s[i] == '"' || s[i] == '\'') && (i == start || s[i - 1] == '='))) {
                const char close = closerOf(s[i]);
                const std::size_t end = s.find(close, i + 1);
                i = end == std::string_view::npos ? s.size() : end + 1;
            } else {
                ++i;
            }
        }
        out.push_back(s.substr(start, i - start));
    }
    return out;
}

/// Text without its {...}, "..." or '...'.
std::string unquoted(std::string_view s) {
    if (s.size() >= 2 && (s.front() == '{' || s.front() == '"' || s.front() == '\'') &&
        s.back() == closerOf(s.front()))
        return std::string(s.substr(1, s.size() - 2));
    if (!s.empty() && (s.front() == '{' || s.front() == '"' || s.front() == '\'')) return std::string(s.substr(1));
    return std::string(s);
}

// --- properties ---------------------------------------------------------------------

/// key -> its words: "point=x 15" gives point -> {"x", "15"}.
using Properties = std::map<std::string, std::vector<std::string>>;

Properties parseProperties(std::string_view text) {
    Properties out;
    std::string* key = nullptr;
    std::string current;
    for (std::string_view w : words(text, false)) {
        const std::size_t eq = findOutside(w, '=');
        if (eq != std::string_view::npos && eq > 0) {
            current = lower(w.substr(0, eq));
            auto& values = out[current];
            values.clear();
            const std::string_view value = w.substr(eq + 1);
            if (!value.empty()) values.push_back(unquoted(value));
            key = &current;
        } else if (key) {
            out[*key].push_back(unquoted(w));   // point=x 15, line=1 0, font="..." split oddly
        }
    }
    return out;
}

const std::string* property(const Properties& p, const std::string& key) {
    const auto it = p.find(key);
    return it == p.end() || it->second.empty() ? nullptr : &it->second.front();
}

struct NamedColor {
    const char* name;
    Rgba color;
};
constexpr std::array<NamedColor, 8> kDs9Colors{{
    {"green", {0, 255, 0, 255}},     {"white", {255, 255, 255, 255}}, {"black", {0, 0, 0, 255}},
    {"red", {255, 0, 0, 255}},       {"blue", {0, 0, 255, 255}},      {"cyan", {0, 255, 255, 255}},
    {"magenta", {255, 0, 255, 255}}, {"yellow", {255, 255, 0, 255}},
}};

std::optional<Rgba> parseColor(std::string_view text) {
    const std::string name = lower(trim(text));
    for (const auto& c : kDs9Colors)
        if (name == c.name) return c.color;
    if (name == "orange") return Rgba{255, 165, 0, 255};
    if (name == "pink") return Rgba{255, 192, 203, 255};
    if (name == "purple") return Rgba{160, 32, 240, 255};
    if (name == "gray" || name == "grey") return Rgba{190, 190, 190, 255};
    if (name.size() == 7 && name[0] == '#') {
        unsigned value = 0;
        for (std::size_t i = 1; i < 7; ++i) {
            const char c = name[i];
            const int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
            if (digit < 0) return std::nullopt;
            value = value * 16 + static_cast<unsigned>(digit);
        }
        return Rgba{static_cast<std::uint8_t>(value >> 16), static_cast<std::uint8_t>((value >> 8) & 0xff),
                    static_cast<std::uint8_t>(value & 0xff), 255};
    }
    return std::nullopt;
}

std::string colorText(const Rgba& c) {
    for (const auto& named : kDs9Colors)
        if (named.color.r == c.r && named.color.g == c.g && named.color.b == c.b) return named.name;
    std::ostringstream out;
    out << '#' << std::hex << std::setfill('0') << std::setw(2) << int(c.r) << std::setw(2) << int(c.g)
        << std::setw(2) << int(c.b);
    return out.str();
}

// --- coordinate systems ---------------------------------------------------------------

enum class SystemKind { Image, Physical, Sky, Unsupported };

struct FileSystem {
    SystemKind kind = SystemKind::Physical;   // ds9's default
    std::string name;   // Sky: "icrs", "fk5", "fk4", "galactic", "ecliptic", or "" (the header's own)
};

std::optional<FileSystem> parseSystem(std::string_view word) {
    const std::string w = lower(trim(word));
    if (w == "image") return FileSystem{SystemKind::Image, w};
    if (w == "physical") return FileSystem{SystemKind::Physical, w};
    if (w == "fk5" || w == "j2000") return FileSystem{SystemKind::Sky, "fk5"};
    if (w == "fk4" || w == "b1950") return FileSystem{SystemKind::Sky, "fk4"};
    if (w == "icrs" || w == "galactic" || w == "ecliptic") return FileSystem{SystemKind::Sky, w};
    if (w == "wcs") return FileSystem{SystemKind::Sky, ""};
    if (w == "linear" || w == "amplifier" || w == "detector" ||
        (w.size() == 4 && w.starts_with("wcs") && w[3] >= 'a' && w[3] <= 'z'))
        return FileSystem{SystemKind::Unsupported, w};
    return std::nullopt;
}

bool equatorial(const std::string& sky) { return sky == "icrs" || sky == "fk5" || sky == "fk4"; }

const std::array<const char*, 5> kSkySystems{"icrs", "fk5", "fk4", "galactic", "ecliptic"};

/// The sky through a frame's celestial header WCS.
class Sky {
public:
    static std::optional<Sky> make(const Ds9Coordinates& c) {
        if (!c.world || !c.world->celestial() || !c.world->wcs()) return std::nullopt;
        Sky sky;
        sky.world_ = c.world;
        sky.lng_ = c.world->wcs()->longitudeAxis();
        sky.lat_ = c.world->wcs()->latitudeAxis();
        sky.system_ = c.world->wcs()->celestialSystem();
        auto base = c.world->toWorld(c.referenceX, c.referenceY);
        if (!base) base = c.world->toWorld(0.0, 0.0);
        if (!base) return std::nullopt;
        sky.base_ = std::move(*base);
        if (sky.lng_ < 0 || sky.lat_ < 0 || static_cast<std::size_t>(std::max(sky.lng_, sky.lat_)) >= sky.base_.size())
            return std::nullopt;
        return sky;
    }

    const std::string& system() const { return system_; }

    std::optional<std::pair<double, double>> toFrame(double lon, double lat) const {
        std::vector<double> w = base_;
        w[static_cast<std::size_t>(lng_)] = lon;
        w[static_cast<std::size_t>(lat_)] = lat;
        return world_->toFrame(w);
    }

    std::optional<std::pair<double, double>> toSky(double x, double y) const {
        const auto w = world_->toWorld(x, y);
        if (!w || static_cast<std::size_t>(std::max(lng_, lat_)) >= w->size()) return std::nullopt;
        return std::pair{(*w)[static_cast<std::size_t>(lng_)], (*w)[static_cast<std::size_t>(lat_)]};
    }

    /// At (lon, lat): the map from offsets in degrees, west and north, to
    /// frame coordinates. ds9's sky angles run from west towards north, so
    /// a shape built in these offsets and mapped through this lands as ds9
    /// draws it, whichever way the image is turned or flipped.
    std::optional<Affine2D> local(double lon, double lat) const {
        const auto p = toFrame(lon, lat);
        if (!p) return std::nullopt;
        constexpr double step = 1.0 / 3600.0;
        const double cosLat = std::max(std::cos(lat * kDegree), 1e-6);
        const auto slope = [&](double dLon, double dLat) -> std::optional<std::pair<double, double>> {
            const auto plus = toFrame(lon + dLon, lat + dLat), minus = toFrame(lon - dLon, lat - dLat);
            if (plus && minus) return std::pair{(plus->first - minus->first) / (2 * step), (plus->second - minus->second) / (2 * step)};
            if (plus) return std::pair{(plus->first - p->first) / step, (plus->second - p->second) / step};
            if (minus) return std::pair{(p->first - minus->first) / step, (p->second - minus->second) / step};
            return std::nullopt;
        };
        const auto east = slope(step / cosLat, 0.0), north = slope(0.0, step);
        if (!east || !north) return std::nullopt;
        const Affine2D t{-east->first, north->first, -east->second, north->second, p->first, p->second};
        if (!std::isfinite(t.determinant()) || t.determinant() == 0.0) return std::nullopt;
        return t;
    }

private:
    const FrameWorld* world_ = nullptr;
    int lng_ = -1, lat_ = -1;
    std::vector<double> base_;
    std::string system_;
};

/// Frame pixels per degree of `t` (a Sky::local map), the same in every
/// direction for a conformal projection.
double pixelsPerDegree(const Affine2D& t) { return std::sqrt(std::abs(t.determinant())); }

// --- geometry -------------------------------------------------------------------------

/// A rectangle mapped through `t` as a box: centre, sides and angle, so an
/// unrotated box under a rotation turns rather than growing to its
/// bounding box. Other shapes go through transformed().
Region mapRegion(Region r, const Affine2D& t) {
    if (r.shape != RegionShape::Rectangle) return transformed(std::move(r), t);
    const auto direction = [&t](double angle) {
        const double ux = std::cos(angle * kDegree), uy = std::sin(angle * kDegree);
        const double vx = t.a * ux + t.b * uy, vy = t.c * ux + t.d * uy;
        return std::pair{std::atan2(vy, vx) / kDegree, std::hypot(vx, vy)};
    };
    auto [mx, my] = t.apply((r.xMin + r.xMax) / 2.0, (r.yMin + r.yMax) / 2.0);
    const auto [angle, alongX] = direction(r.angle);
    const double w = r.width() * alongX, h = r.height() * direction(r.angle + 90.0).second;
    r.xMin = mx - w / 2.0;
    r.xMax = mx + w / 2.0;
    r.yMin = my - h / 2.0;
    r.yMax = my + h / 2.0;
    r.cx = mx;
    r.cy = my;
    r.angle = angle;
    return r;
}

/// A box turned by a multiple of 90° (to rounding) as an unrotated one, so
/// it can be an ROI or a trim.
void squareUp(Region& r) {
    if (r.shape != RegionShape::Rectangle || r.angle == 0.0) return;
    const double quarter = std::remainder(r.angle, 90.0);
    if (std::abs(quarter) > 1e-7) return;
    const double mx = (r.xMin + r.xMax) / 2.0, my = (r.yMin + r.yMax) / 2.0;
    double w = r.width(), h = r.height();
    if (std::abs(std::remainder(r.angle, 180.0)) > 45.0) std::swap(w, h);
    r.xMin = mx - w / 2.0;
    r.xMax = mx + w / 2.0;
    r.yMin = my - h / 2.0;
    r.yMax = my + h / 2.0;
    r.angle = 0.0;
}

double normalAngle(double degrees) {
    double a = std::fmod(degrees, 360.0);
    if (a < 0) a += 360.0;
    if (std::abs(a) < 1e-9 || std::abs(a - 360.0) < 1e-9) a = 0.0;
    return a;
}

// --- values ---------------------------------------------------------------------------

/// "12:34:56.7", "-01:02:03", "12h34m56.7s", "-1d02m03s": the value in the
/// units of its first field, and whether it was written in hours.
std::optional<std::pair<double, bool>> parseSexagesimal(std::string_view s) {
    s = trim(s);
    bool negative = false;
    if (!s.empty() && (s.front() == '-' || s.front() == '+')) {
        negative = s.front() == '-';
        s.remove_prefix(1);
    }
    std::array<double, 3> parts{0, 0, 0};
    bool hours = false;
    std::size_t count = 0;
    if (s.find(':') != std::string_view::npos) {
        for (std::string_view field : splitOutside(s, ':')) {
            if (count == 3 || !parseNumber(field, parts[count]) || parts[count] < 0) return std::nullopt;
            ++count;
        }
    } else {
        std::size_t start = 0;
        for (std::size_t i = 0; i < s.size(); ++i) {
            const char c = static_cast<char>(std::tolower(static_cast<unsigned char>(s[i])));
            if (c != 'h' && c != 'd' && c != 'm' && c != 's') continue;
            if (count == 3 || !parseNumber(s.substr(start, i - start), parts[count]) || parts[count] < 0)
                return std::nullopt;
            if (count == 0) hours = c == 'h';
            ++count;
            start = i + 1;
        }
        if (count == 0 || start != s.size()) return std::nullopt;
    }
    if (count == 0) return std::nullopt;
    const double value = parts[0] + parts[1] / 60.0 + parts[2] / 3600.0;
    return std::pair{negative ? -value : value, hours};
}

/// A sky coordinate in degrees: sexagesimal (a longitude in hours for the
/// equatorial systems, unless written with 'd'), or decimal degrees.
std::optional<double> parseSkyCoordinate(std::string_view s, bool longitude, const std::string& system) {
    s = trim(s);
    double value = 0.0;
    if (parseNumber(s, value)) return value;
    if (!s.empty() && (s.back() == 'd' || s.back() == 'D') && parseNumber(s.substr(0, s.size() - 1), value))
        return value;
    const auto sexagesimal = parseSexagesimal(s);
    if (!sexagesimal) return std::nullopt;
    const bool colons = s.find(':') != std::string_view::npos;
    const bool inHours = sexagesimal->second || (colons && longitude && equatorial(system));
    return inHours ? sexagesimal->first * 15.0 : sexagesimal->first;
}

enum class SizeUnit { File, Degree, Pixel };
struct Size {
    double value = 0.0;
    SizeUnit unit = SizeUnit::File;
};

/// A length: a number, or with ″ (written "), ′ ('), d (degrees), r
/// (radians), i or p (pixels).
std::optional<Size> parseSize(std::string_view s) {
    s = trim(s);
    if (s.empty()) return std::nullopt;
    double value = 0.0;
    if (parseNumber(s, value)) return Size{value, SizeUnit::File};
    const char unit = static_cast<char>(std::tolower(static_cast<unsigned char>(s.back())));
    if (!parseNumber(s.substr(0, s.size() - 1), value)) return std::nullopt;
    switch (unit) {
    case '"': return Size{value / 3600.0, SizeUnit::Degree};
    case '\'': return Size{value / 60.0, SizeUnit::Degree};
    case 'd': return Size{value, SizeUnit::Degree};
    case 'r': return Size{value / kDegree, SizeUnit::Degree};
    case 'i':
    case 'p': return Size{value, SizeUnit::Pixel};
    default: return std::nullopt;
    }
}

struct ReadError {
    std::string message;
};

// --- reading --------------------------------------------------------------------------

class Reader {
public:
    explicit Reader(const Ds9Coordinates& c) : coordinates_(c), sky_(Sky::make(c)) { setSystem(FileSystem{}); }

    Ds9ReadResult read(std::string_view text) {
        std::size_t lineNumber = 0;
        std::size_t start = 0;
        while (start <= text.size()) {
            std::size_t end = text.find('\n', start);
            if (end == std::string_view::npos) end = text.size();
            ++lineNumber;
            line_ = lineNumber;
            std::string_view line = text.substr(start, end - start);
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            readLine(line);
            start = end + 1;
        }
        return std::move(result_);
    }

private:
    void warn(const std::string& message) {
        result_.warnings.push_back("line " + std::to_string(line_) + ": " + message);
    }

    void setSystem(FileSystem system) {
        system_ = std::move(system);
        // ds9 counts pixels from 1; physical goes through LTM/LTV first.
        fileToFrame_ = coordinates_.imageToFrame * Affine2D::translation(-1.0, -1.0);
        if (system_.kind == SystemKind::Physical && coordinates_.physicalToImage)
            fileToFrame_ = fileToFrame_ * *coordinates_.physicalToImage;
    }

    void readLine(std::string_view line) {
        line = trim(line);
        if (line.empty()) return;
        std::string_view code = line, props;
        if (const std::size_t hash = findOutside(line, '#'); hash != std::string_view::npos) {
            code = trim(line.substr(0, hash));
            props = trim(line.substr(hash + 1));
            if (code.empty()) {
                // ds9 writes a few shapes as comments: "# text(1,2) text={a}",
                // "# vector(...)", "# composite(...)".
                const std::size_t open = props.find('(');
                const std::string word = lower(trim(props.substr(0, open)));
                static const std::array<const char*, 8> commented{"text",    "vector",  "composite", "ruler",
                                                                   "compass", "segment", "projection", "line"};
                if (open == std::string_view::npos ||
                    std::find(commented.begin(), commented.end(), word) == commented.end())
                    return;   // a plain comment
                const std::size_t shapeEnd = matchingParenthesis(props, open);
                if (shapeEnd == std::string_view::npos) {
                    warn("'" + word + "' is not closed with ')'");
                    return;
                }
                code = props.substr(0, shapeEnd + 1);
                props = trim(props.substr(shapeEnd + 1));
            }
        }
        const std::vector<std::string_view> pieces = splitOutside(code, ';');
        for (std::size_t i = 0; i < pieces.size(); ++i) {
            const std::string_view piece = trim(pieces[i]);
            if (piece.empty()) continue;
            readPiece(piece, i + 1 == pieces.size() ? props : std::string_view{});
        }
    }

    void readPiece(std::string_view piece, std::string_view props) {
        const std::string first = lower(words(piece, false).front());
        if (first == "global") {
            for (auto& [key, values] : parseProperties(piece.substr(6))) globals_[key] = values;
            for (auto& [key, values] : parseProperties(props)) globals_[key] = values;
            return;
        }
        if (piece.find('(') == std::string_view::npos) {
            if (const auto system = parseSystem(piece)) {
                setSystem(*system);
                return;
            }
            if (first == "tile" || first == "version") return;
            warn("'" + std::string(piece) + "' is not understood");
            return;
        }
        try {
            readShape(piece, props);
        } catch (const ReadError& e) {
            warn(e.message);
        }
    }

    // A shape: [+|-][marker ]name(args)
    void readShape(std::string_view piece, std::string_view propsText) {
        if (piece.front() == '+' || piece.front() == '-') piece = trim(piece.substr(1));
        const std::size_t open = piece.find('(');
        const std::size_t close = matchingParenthesis(piece, open);
        if (close == std::string_view::npos) throw ReadError{"a shape's '(' is not closed"};
        std::vector<std::string_view> nameWords = words(piece.substr(0, open), false);
        if (nameWords.empty()) throw ReadError{"a shape has no name"};
        const std::string name = lower(nameWords.back());
        std::optional<PointMarker> marker;
        if (nameWords.size() == 2 && name == "point") {
            marker = parsePointMarker(lower(nameWords.front()));
            if (!marker) throw ReadError{"'" + std::string(nameWords.front()) + "' is not a point type"};
        } else if (nameWords.size() != 1) {
            throw ReadError{"'" + std::string(piece.substr(0, open)) + "' is not a region shape"};
        }
        const std::vector<std::string_view> args = words(piece.substr(open + 1, close - open - 1), true);
        Properties props = globals_;
        for (auto& [key, values] : parseProperties(propsText)) props[key] = values;

        static const std::array<const char*, 9> unsupported{"annulus",    "panda",   "epanda",  "bpanda",   "cpanda",
                                                             "projection", "segment", "ruler",   "compass"};
        if (name == "composite") throw ReadError{"composite regions are not supported"};
        if (std::find(unsupported.begin(), unsupported.end(), name) != unsupported.end())
            throw ReadError{name + " regions are not supported"};

        if (system_.kind == SystemKind::Unsupported)
            throw ReadError{"'" + system_.name + "' coordinates are not supported"};
        if (system_.kind == SystemKind::Sky) checkSky();

        Region r = build(name, args, props, marker);
        style(r, props);
        squareUp(r);
        r.source = "ds9";
        result_.regions.push_back(std::move(r));
    }

    void checkSky() const {
        const std::string wanted = system_.name.empty() ? std::string("wcs") : system_.name;
        if (!sky_)
            throw ReadError{wanted + " coordinates need a celestial WCS in the image header"};
        if (system_.name.empty()) return;   // "wcs": the header's own
        const std::string& have = sky_->system();
        const bool same = have == system_.name ||
                          ((have == "fk5" || have == "icrs") && (system_.name == "fk5" || system_.name == "icrs"));
        if (!same)
            throw ReadError{system_.name + " coordinates need a header WCS in " + system_.name + "; this image's is in " +
                            (have.empty() ? std::string("an unknown system") : have) +
                            " (converting between sky systems is not supported)"};
    }

    double number(std::string_view s, const char* what) const {
        double v = 0.0;
        if (!parseNumber(s, v)) throw ReadError{"'" + std::string(s) + "' is not a " + what};
        return v;
    }

    void needArgs(const std::string& name, const std::vector<std::string_view>& args, std::size_t min,
                  std::size_t max) const {
        if (args.size() < min || args.size() > max)
            throw ReadError{name + " needs " +
                            (min == max ? std::to_string(min) : std::to_string(min) + " to " + std::to_string(max)) +
                            " values, not " + std::to_string(args.size())};
    }

    // Where a shape is anchored: in file coordinates for the pixel systems,
    // as Sky::local for the sky (the shape is then built about (0, 0)).
    struct Anchor {
        double x = 0.0, y = 0.0;   // file coordinates; (0, 0) for the sky
        Affine2D toFrame;          // file or sky-offset coordinates -> frame
        double sizeScale = 1.0;    // a size's File units -> the shape's units
        double pixelsPerUnit = 1.0;   // frame pixels per unit of the shape's coordinates
    };

    Anchor anchor(std::string_view xs, std::string_view ys) const {
        Anchor a;
        if (system_.kind == SystemKind::Sky) {
            const std::string& sys = system_.name.empty() ? sky_->system() : system_.name;
            const auto lon = parseSkyCoordinate(xs, true, sys), lat = parseSkyCoordinate(ys, false, sys);
            if (!lon || !lat) throw ReadError{"'" + std::string(xs) + ", " + std::string(ys) + "' is not a sky position"};
            const auto local = sky_->local(*lon, *lat);
            if (!local) throw ReadError{"the position is outside the image's WCS"};
            a.toFrame = *local;
            a.pixelsPerUnit = pixelsPerDegree(*local);
            return a;
        }
        a.x = number(xs, "coordinate");
        a.y = number(ys, "coordinate");
        a.toFrame = fileToFrame_;
        a.pixelsPerUnit = std::sqrt(std::abs(fileToFrame_.determinant()));
        return a;
    }

    /// A length in the anchor's units (degrees for the sky, file pixels otherwise).
    double size(std::string_view s, const Anchor& a) const {
        const auto parsed = parseSize(s);
        if (!parsed) throw ReadError{"'" + std::string(s) + "' is not a size"};
        double value = parsed->value;
        switch (parsed->unit) {
        case SizeUnit::File: break;
        case SizeUnit::Pixel: value = value / a.pixelsPerUnit; break;   // frame pixels -> units
        case SizeUnit::Degree:
            if (system_.kind != SystemKind::Sky) {
                if (!sky_) throw ReadError{"'" + std::string(s) + "' is an angle, and the image has no celestial WCS"};
                const auto [fx, fy] = a.toFrame.apply(a.x, a.y);
                const auto at = sky_->toSky(fx, fy);
                const auto local = at ? sky_->local(at->first, at->second) : std::nullopt;
                if (!local) throw ReadError{"the position is outside the image's WCS"};
                value = value * pixelsPerDegree(*local) / a.pixelsPerUnit;
            }
            break;
        }
        return std::abs(value);
    }

    std::pair<double, double> vertex(std::string_view xs, std::string_view ys) const {
        if (system_.kind == SystemKind::Sky) {
            const std::string& sys = system_.name.empty() ? sky_->system() : system_.name;
            const auto lon = parseSkyCoordinate(xs, true, sys), lat = parseSkyCoordinate(ys, false, sys);
            if (!lon || !lat) throw ReadError{"'" + std::string(xs) + ", " + std::string(ys) + "' is not a sky position"};
            const auto p = sky_->toFrame(*lon, *lat);
            if (!p) throw ReadError{"a point is outside the image's WCS"};
            return *p;
        }
        return fileToFrame_.apply(number(xs, "coordinate"), number(ys, "coordinate"));
    }

    Region build(const std::string& name, const std::vector<std::string_view>& args, const Properties& props,
                 std::optional<PointMarker> marker) const {
        const auto angleArg = [&](std::size_t i) { return i < args.size() ? number(args[i], "angle") : 0.0; };
        if (name == "circle") {
            needArgs(name, args, 3, 3);
            const Anchor a = anchor(args[0], args[1]);
            return mapRegion(Region::circle(a.x, a.y, size(args[2], a)), a.toFrame);
        }
        if (name == "ellipse") {
            if (args.size() > 5) throw ReadError{"elliptical annuli are not supported"};
            needArgs(name, args, 4, 5);
            const Anchor a = anchor(args[0], args[1]);
            return mapRegion(Region::ellipse(a.x, a.y, size(args[2], a), size(args[3], a), angleArg(4)), a.toFrame);
        }
        if (name == "box") {
            if (args.size() > 5) throw ReadError{"box annuli are not supported"};
            needArgs(name, args, 4, 5);
            const Anchor a = anchor(args[0], args[1]);
            return mapRegion(Region::box(a.x, a.y, size(args[2], a), size(args[3], a), angleArg(4)), a.toFrame);
        }
        if (name == "polygon") {
            if (args.size() < 6 || args.size() % 2 != 0)
                throw ReadError{"polygon needs at least three x, y pairs"};
            std::vector<std::pair<double, double>> points;
            for (std::size_t i = 0; i < args.size(); i += 2) points.push_back(vertex(args[i], args[i + 1]));
            return Region::polygon(std::move(points));
        }
        if (name == "point") {
            needArgs(name, args, 2, 2);
            PointMarker m = marker.value_or(PointMarker::Circle);
            double markerSize = 11.0;
            if (const auto it = props.find("point"); it != props.end()) {
                if (!it->second.empty()) {
                    const auto parsed = parsePointMarker(lower(it->second[0]));
                    if (!parsed) throw ReadError{"'" + it->second[0] + "' is not a point type"};
                    if (!marker) m = *parsed;
                }
                if (it->second.size() > 1) markerSize = std::clamp(number(it->second[1], "point size"), 1.0, 200.0);
            }
            const auto [x, y] = vertex(args[0], args[1]);
            return Region::point(x, y, m, markerSize);
        }
        if (name == "line") {
            needArgs(name, args, 4, 4);
            const auto [x0, y0] = vertex(args[0], args[1]);
            const auto [x1, y1] = vertex(args[2], args[3]);
            bool start = false, end = false;
            if (const auto it = props.find("line"); it != props.end()) {
                start = !it->second.empty() && it->second[0] == "1";
                end = it->second.size() > 1 && it->second[1] == "1";
            }
            return Region::line(x0, y0, x1, y1, start, end);
        }
        if (name == "vector") {
            needArgs(name, args, 4, 4);
            const Anchor a = anchor(args[0], args[1]);
            const std::string* arrow = property(props, "vector");
            return mapRegion(Region::vector(a.x, a.y, size(args[2], a), number(args[3], "angle"), !arrow || *arrow == "1"),
                             a.toFrame);
        }
        if (name == "text") {
            needArgs(name, args, 2, 3);
            std::string text = args.size() == 3 ? unquoted(args[2]) : std::string();
            if (text.empty())
                if (const std::string* t = property(props, "text")) text = *t;
            if (text.empty()) throw ReadError{"text has no text"};
            double angle = 0.0;
            if (const std::string* t = property(props, "textangle")) angle = number(*t, "angle");
            const Anchor a = anchor(args[0], args[1]);
            Region r = mapRegion(Region::text(a.x, a.y, text, angle), a.toFrame);
            if (const auto it = props.find("font"); it != props.end())
                for (const std::string& w : it->second)
                    for (std::string_view part : words(w, false)) {
                        double v = 0.0;
                        if (parseNumber(part, v) && v > 0) {
                            r.markerSize = std::min(v, 200.0);
                            break;
                        }
                    }
            return r;
        }
        throw ReadError{"'" + name + "' is not a region shape"};
    }

    void style(Region& r, const Properties& props) {
        if (r.shape != RegionShape::Text) {
            const std::string* text = property(props, "text");
            const std::string* tag = property(props, "tag");
            if (text && !text->empty()) {
                r.name = *text;
                r.style.showLabel = true;
            } else {
                r.name = tag && !tag->empty() ? *tag : std::string(regionShapeName(r.shape));
                r.style.showLabel = false;
            }
        }
        if (const std::string* c = property(props, "color")) {
            if (const auto color = parseColor(*c)) r.style.color = *color;
            else warn("color '" + *c + "' is not known; drawn in green");
        }
        if (const std::string* w = property(props, "width")) {
            double width = 0.0;
            if (parseNumber(*w, width) && width > 0 && width != 1.0) r.style.lineWidth = std::min(width, 20.0);
        }
        if (const std::string* d = property(props, "dash"); d && *d == "1") r.style.line = LineStyle::Dashed;
        if (const std::string* f = property(props, "fill"); f && *f == "1") {
            r.style.fill = r.style.color;
            r.style.fill.a = 96;
        }
    }

    const Ds9Coordinates& coordinates_;
    std::optional<Sky> sky_;
    FileSystem system_;
    Affine2D fileToFrame_;
    Properties globals_;
    std::size_t line_ = 0;
    Ds9ReadResult result_;
};

// --- writing --------------------------------------------------------------------------

std::string fixed(double v, int decimals) {
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << std::fixed << std::setprecision(decimals) << v;
    std::string s = out.str();
    if (s.find('.') != std::string::npos) {
        while (s.back() == '0') s.pop_back();
        if (s.back() == '.') s.pop_back();
    }
    if (s == "-0") s = "0";
    return s;
}

/// Text in ds9's {...}, or "..." / '...' when it holds braces.
std::string quoted(const std::string& text) {
    std::string t = text;
    std::replace(t.begin(), t.end(), '\n', ' ');
    std::replace(t.begin(), t.end(), '\r', ' ');
    if (t.find_first_of("{}") == std::string::npos) return "{" + t + "}";
    if (t.find('"') == std::string::npos) return "\"" + t + "\"";
    std::replace(t.begin(), t.end(), '\'', '`');
    return "'" + t + "'";
}

class Writer {
public:
    Writer(Ds9System system, const Ds9Coordinates& c)
        : system_(system), sky_(Sky::make(c)),
          frameToFile_(Affine2D::translation(1.0, 1.0) * c.imageToFrame.inverse()) {}

    Ds9WriteResult write(std::span<const Region> regions) {
        std::string& out = result_.text;
        out = "# Region file format: DS9 version 4.1\n# Written by FVoyager\n"
              "global color=green dashlist=8 3 width=1 font=\"helvetica 10 normal roman\" select=1 highlite=1 dash=0 "
              "fixed=0 edit=1 move=1 delete=1 include=1 source=1\n";
        if (system_ == Ds9System::Sky) {
            if (!sky_ || std::find(kSkySystems.begin(), kSkySystems.end(), sky_->system()) == kSkySystems.end()) {
                result_.warnings.push_back("no regions written: the image has no celestial WCS in a system ds9 names");
                return std::move(result_);
            }
            out += sky_->system() + "\n";
        } else {
            out += "image\n";
        }
        for (const Region& r : regions) {
            const std::string label = r.name.empty() ? std::string(regionShapeName(r.shape)) : r.name;
            const std::optional<std::string> shape = system_ == Ds9System::Sky ? skyShape(r) : imageShape(r);
            if (!shape) {
                result_.warnings.push_back("'" + label + "' left out: it is outside the image's WCS");
                continue;
            }
            out += *shape + properties(r) + "\n";
        }
        return std::move(result_);
    }

private:
    static std::string join(std::initializer_list<std::string> values) {
        std::string s;
        for (const std::string& v : values) {
            if (!s.empty()) s += ',';
            s += v;
        }
        return s;
    }

    std::optional<std::string> imageShape(const Region& frameRegion) const {
        const Region r = mapRegion(frameRegion, frameToFile_);
        const auto c = [](double v) { return fixed(v, 6); };
        const double mx = (r.xMin + r.xMax) / 2.0, my = (r.yMin + r.yMax) / 2.0;
        switch (r.shape) {
        case RegionShape::Rectangle:
            return "box(" + join({c(mx), c(my), c(r.width()), c(r.height()), fixed(normalAngle(r.angle), 4)}) + ")";
        case RegionShape::Circle: return "circle(" + join({c(r.cx), c(r.cy), c(r.rx)}) + ")";
        case RegionShape::Ellipse:
            return "ellipse(" + join({c(r.cx), c(r.cy), c(r.rx), c(r.ry), fixed(normalAngle(r.angle), 4)}) + ")";
        case RegionShape::Polygon: {
            std::string s = "polygon(";
            for (std::size_t i = 0; i < r.points.size(); ++i)
                s += (i ? "," : "") + c(r.points[i].first) + "," + c(r.points[i].second);
            return s + ")";
        }
        case RegionShape::Point: return "point(" + join({c(r.cx), c(r.cy)}) + ")";
        case RegionShape::Line:
            if (r.points.size() != 2) return std::nullopt;
            return "line(" + join({c(r.points[0].first), c(r.points[0].second), c(r.points[1].first), c(r.points[1].second)}) + ")";
        case RegionShape::Text: return "text(" + join({c(r.cx), c(r.cy)}) + ")";
        case RegionShape::Vector:
            return "vector(" + join({c(r.cx), c(r.cy), c(r.rx), fixed(normalAngle(r.angle), 4)}) + ")";
        }
        return std::nullopt;
    }

    std::optional<std::string> skyShape(const Region& r) const {
        const auto deg = [](double v) { return fixed(v, 8); };
        const auto arcsec = [](double degrees) { return fixed(degrees * 3600.0, 4) + "\""; };
        const auto lonText = [&](double lon) { return deg(normalAngle(lon)); };
        // Centre-based shapes: built about (0, 0) in degrees west and north.
        const auto local = [&](double x, double y) -> std::optional<std::tuple<double, double, Region>> {
            const auto at = sky_->toSky(x, y);
            if (!at) return std::nullopt;
            const auto t = sky_->local(at->first, at->second);
            if (!t) return std::nullopt;
            return std::tuple{at->first, at->second, mapRegion(r, t->inverse())};
        };
        const auto vertex = [&](double x, double y) -> std::optional<std::string> {
            const auto at = sky_->toSky(x, y);
            if (!at) return std::nullopt;
            return lonText(at->first) + "," + deg(at->second);
        };
        switch (r.shape) {
        case RegionShape::Rectangle: {
            const auto l = local((r.xMin + r.xMax) / 2.0, (r.yMin + r.yMax) / 2.0);
            if (!l) return std::nullopt;
            const auto& [lon, lat, s] = *l;
            return "box(" + join({lonText(lon), deg(lat), arcsec(s.width()), arcsec(s.height()), fixed(normalAngle(s.angle), 4)}) + ")";
        }
        case RegionShape::Circle: {
            const auto l = local(r.cx, r.cy);
            if (!l) return std::nullopt;
            const auto& [lon, lat, s] = *l;
            return "circle(" + join({lonText(lon), deg(lat), arcsec(s.rx)}) + ")";
        }
        case RegionShape::Ellipse: {
            const auto l = local(r.cx, r.cy);
            if (!l) return std::nullopt;
            const auto& [lon, lat, s] = *l;
            return "ellipse(" + join({lonText(lon), deg(lat), arcsec(s.rx), arcsec(s.ry), fixed(normalAngle(s.angle), 4)}) + ")";
        }
        case RegionShape::Vector: {
            const auto l = local(r.cx, r.cy);
            if (!l) return std::nullopt;
            const auto& [lon, lat, s] = *l;
            return "vector(" + join({lonText(lon), deg(lat), arcsec(s.rx), fixed(normalAngle(s.angle), 4)}) + ")";
        }
        case RegionShape::Text:
        case RegionShape::Point: {
            const auto v = vertex(r.cx, r.cy);
            if (!v) return std::nullopt;
            return std::string(r.shape == RegionShape::Text ? "text(" : "point(") + *v + ")";
        }
        case RegionShape::Polygon:
        case RegionShape::Line: {
            if (r.shape == RegionShape::Line && r.points.size() != 2) return std::nullopt;
            std::string s = r.shape == RegionShape::Line ? "line(" : "polygon(";
            for (std::size_t i = 0; i < r.points.size(); ++i) {
                const auto v = vertex(r.points[i].first, r.points[i].second);
                if (!v) return std::nullopt;
                s += (i ? "," : "") + *v;
            }
            return s + ")";
        }
        }
        return std::nullopt;
    }

    /// The text angle as written: in the sky system's sense for Sky.
    std::optional<double> textAngle(const Region& r) const {
        if (system_ == Ds9System::Image) return mapRegion(r, frameToFile_).angle;
        const auto at = sky_->toSky(r.cx, r.cy);
        const auto t = at ? sky_->local(at->first, at->second) : std::nullopt;
        if (!t) return std::nullopt;
        return mapRegion(r, t->inverse()).angle;
    }

    std::string properties(const Region& r) const {
        std::vector<std::string> p;
        const RegionStyle& s = r.style;
        if (r.shape == RegionShape::Text) {
            p.push_back("text=" + quoted(r.name));
            if (const auto angle = textAngle(r); angle && normalAngle(*angle) != 0.0)
                p.push_back("textangle=" + fixed(normalAngle(*angle), 4));
            if (r.markerSize > 0)
                p.push_back("font=\"helvetica " + std::to_string(std::lround(r.markerSize)) + " normal roman\"");
        } else if (!r.shownLabel().empty() && s.showLabel) {
            p.push_back("text=" + quoted(r.shownLabel()));
        } else if (!r.name.empty() && r.name != regionShapeName(r.shape)) {
            p.push_back("tag=" + quoted(r.name));
        }
        if (s.color != RegionStyle{}.color) p.push_back("color=" + colorText(s.color));
        if (s.lineWidth > 0.0 && std::lround(s.lineWidth) != 1)
            p.push_back("width=" + std::to_string(std::max(1L, std::lround(s.lineWidth))));
        if (s.effectiveLine() != LineStyle::Solid) p.push_back("dash=1");
        if (s.filled()) p.push_back("fill=1");
        if (r.shape == RegionShape::Point)
            p.push_back("point=" + std::string(pointMarkerName(r.marker)) + " " +
                        std::to_string(std::max(1L, std::lround(r.markerSize))));
        if (r.shape == RegionShape::Line)
            p.push_back(std::string("line=") + (r.arrowStart ? "1" : "0") + " " + (r.arrowEnd ? "1" : "0"));
        if (r.shape == RegionShape::Vector) p.push_back(std::string("vector=") + (r.arrowEnd ? "1" : "0"));
        if (p.empty()) return {};
        std::string out = " #";
        for (const std::string& item : p) out += " " + item;
        return out;
    }

    Ds9System system_;
    std::optional<Sky> sky_;
    Affine2D frameToFile_;   // Image: frame -> ds9 image coordinates
    Ds9WriteResult result_;
};

} // namespace

std::optional<Affine2D> ds9PhysicalToImage(const Metadata& header) {
    const auto ltm11 = header.number("LTM1_1"), ltm12 = header.number("LTM1_2");
    const auto ltm21 = header.number("LTM2_1"), ltm22 = header.number("LTM2_2");
    const auto ltv1 = header.number("LTV1"), ltv2 = header.number("LTV2");
    if (!ltm11 && !ltm12 && !ltm21 && !ltm22 && !ltv1 && !ltv2) return std::nullopt;
    const Affine2D t{ltm11.value_or(1.0), ltm12.value_or(0.0), ltm21.value_or(0.0),
                     ltm22.value_or(1.0), ltv1.value_or(0.0),  ltv2.value_or(0.0)};
    if (!t.invertible() || !std::isfinite(t.determinant())) return std::nullopt;
    return t;
}

Ds9ReadResult readDs9Regions(std::string_view text, const Ds9Coordinates& coordinates) {
    return Reader(coordinates).read(text);
}

Ds9WriteResult writeDs9Regions(std::span<const Region> regions, Ds9System system, const Ds9Coordinates& coordinates) {
    return Writer(system, coordinates).write(regions);
}

std::optional<std::string> ds9SkyUnavailable(const FrameWorld* world) {
    if (!world || !world->celestial() || !world->wcs()) return "the image has no celestial WCS";
    const std::string& system = world->wcs()->celestialSystem();
    if (std::find(kSkySystems.begin(), kSkySystems.end(), system) == kSkySystems.end())
        return "its WCS is in " + system + ", which ds9 region files have no name for";
    return std::nullopt;
}

} // namespace fv
