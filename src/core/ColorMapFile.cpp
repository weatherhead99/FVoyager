#include "fv/core/ColorMapFile.h"

#include <QByteArray>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QSaveFile>
#include <QString>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <utility>

namespace fv {

namespace {

namespace fs = std::filesystem;

/// r, g, b, a in colour levels (0..255), unrounded.
using Channels = std::array<double, 4>;

constexpr qint64 kMaxFileSize = 8 * 1024 * 1024;

[[noreturn]] void bad(const std::string& what) { throw std::invalid_argument(what); }

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string extensionOf(std::string_view fileName) { return lower(fs::path(std::string(fileName)).extension().string()); }

std::string stemOf(std::string_view fileName) { return fs::path(std::string(fileName)).stem().string(); }

QString toQString(const fs::path& p) {
#ifdef _WIN32
    return QString::fromStdWString(p.wstring());
#else
    return QFile::decodeName(QByteArray::fromStdString(p.string()));
#endif
}

std::uint8_t level(double v) { return static_cast<std::uint8_t>(std::clamp(std::lround(v), 0L, 255L)); }

Rgba toRgba(const Channels& c) { return Rgba{level(c[0]), level(c[1]), level(c[2]), level(c[3])}; }

/// A number in the C locale (QByteArray's parser ignores the user's locale).
std::optional<double> number(const QByteArray& token) {
    bool ok = false;
    const double v = token.toDouble(&ok);
    if (!ok || !std::isfinite(v)) return std::nullopt;
    return v;
}

QList<QByteArray> lines(std::string_view bytes) {
    QList<QByteArray> out = QByteArray(bytes.data(), static_cast<qsizetype>(bytes.size())).split('\n');
    for (QByteArray& l : out) l = l.trimmed();   // also drops '\r'
    return out;
}

bool isComment(const QByteArray& line) {
    return line.startsWith('#') || line.startsWith('%') || line.startsWith('!') || line.startsWith("//");
}

/// Fields of a table row: separated by spaces, tabs, commas or semicolons.
QList<QByteArray> fields(QByteArray line) {
    for (char& c : line)
        if (c == ',' || c == ';' || c == '\t') c = ' ';
    return line.simplified().split(' ');
}

bool looksBinary(std::string_view bytes) {
    return std::any_of(bytes.begin(), bytes.end(), [](char ch) {
        const auto c = static_cast<unsigned char>(ch);
        return c < 9 || (c > 13 && c < 32) || c == 127;
    });
}

std::string lineNo(qsizetype i) { return "line " + std::to_string(i + 1); }

/// Drops a stop that repeats the one before it (same position and colour).
std::vector<ColorStop> dedupe(std::vector<ColorStop> stops) {
    stops.erase(std::unique(stops.begin(), stops.end()), stops.end());
    return stops;
}

/// A channel given as (x, value) points, sorted by x; constant beyond the ends.
double valueAt(const std::vector<std::pair<double, double>>& points, double x) {
    if (x <= points.front().first) return points.front().second;
    if (x >= points.back().first) return points.back().second;
    const auto hi = std::upper_bound(points.begin(), points.end(), x,
                                     [](double v, const std::pair<double, double>& p) { return v < p.first; });
    const auto lo = hi - 1;
    const double span = hi->first - lo->first;
    const double f = span > 0.0 ? (x - lo->first) / span : 0.0;
    return lo->second + (hi->second - lo->second) * f;
}

/// Stops at every position any channel has a point at, each channel
/// interpolated on its own. Channels are r, g, b, a in levels.
std::vector<ColorStop> mergeChannels(std::array<std::vector<std::pair<double, double>>, 4> channels) {
    std::vector<double> positions;
    for (auto& c : channels) {
        std::stable_sort(c.begin(), c.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        for (const auto& p : c) positions.push_back(p.first);
    }
    std::sort(positions.begin(), positions.end());
    positions.erase(std::unique(positions.begin(), positions.end()), positions.end());
    std::vector<ColorStop> stops;
    for (double x : positions) {
        Channels v{};
        for (std::size_t i = 0; i < 4; ++i) v[i] = valueAt(channels[i], x);
        stops.push_back(ColorStop{x, toRgba(v)});
    }
    return stops;
}

// --- tables: ds9 .lut, plain text tables, ImageJ text LUTs ------------------

ColorMap parseTable(std::string_view bytes, std::string_view fileName) {
    const QList<QByteArray> text = lines(bytes);
    std::vector<std::vector<double>> rows;
    std::size_t columns = 0;
    qsizetype firstRow = 0;
    bool indexHeader = false;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QByteArray& line = text[i];
        if (line.isEmpty() || isComment(line)) continue;
        std::vector<double> row;
        bool numeric = true;
        for (const QByteArray& f : fields(line)) {
            const auto v = number(f);
            if (!v) {
                numeric = false;
                break;
            }
            row.push_back(*v);
        }
        if (!numeric) {
            if (rows.empty()) {   // a header line
                indexHeader = indexHeader || line.toLower().contains("index");
                continue;
            }
            bad(lineNo(i) + " is not a row of numbers");
        }
        if (columns == 0) {
            if (row.size() < 3 || row.size() > 5)
                bad(lineNo(i) + " has " + std::to_string(row.size()) +
                    " numbers; a colour table needs 3 (r g b) or 4 (r g b a)");
            columns = row.size();
            firstRow = i;
        } else if (row.size() != columns) {
            bad(lineNo(i) + " has " + std::to_string(row.size()) + " numbers, but " + lineNo(firstRow) + " has " +
                std::to_string(columns));
        }
        rows.push_back(std::move(row));
    }
    if (rows.size() < 2) bad("a colour table needs at least two rows");

    // An index column first (ImageJ's text LUTs: Index Red Green Blue).
    bool index = columns == 5;
    if (columns == 4 && !index) {
        const double start = rows.front()[0];
        bool consecutive = start == 0.0 || start == 1.0;
        for (std::size_t i = 0; consecutive && i < rows.size(); ++i) consecutive = rows[i][0] == start + double(i);
        const bool lastConstant = std::all_of(rows.begin(), rows.end(), [&](const auto& r) { return r[3] == rows.front()[3]; });
        index = consecutive && (indexHeader || !lastConstant);
    }
    if (index)
        for (auto& r : rows) r.erase(r.begin());

    double top = 0.0, bottom = 0.0;
    for (const auto& r : rows)
        for (double v : r) {
            top = std::max(top, v);
            bottom = std::min(bottom, v);
        }
    if (bottom < 0.0 || top > 255.0) bad("colour values must be 0–1 or 0–255");
    const double scale = top > 1.0 ? 1.0 : 255.0;

    std::vector<ColorStop> stops;
    const double last = double(rows.size() - 1);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto& r = rows[i];
        stops.push_back(ColorStop{double(i) / last, toRgba(Channels{r[0] * scale, r[1] * scale, r[2] * scale,
                                                                   r.size() > 3 ? r[3] * scale : 255.0})});
    }
    return ColorMap(thinColorStops(stops), stemOf(fileName));
}

// --- ImageJ binary LUTs -------------------------------------------------

bool isImageJBinary(std::string_view bytes) {
    return bytes.size() == 768 || (bytes.size() == 800 && bytes.substr(0, 4) == "ICOL");
}

ColorMap parseImageJ(std::string_view bytes, std::string_view fileName) {
    const std::size_t at = bytes.size() == 800 ? 32 : 0;
    const auto byte = [&](std::size_t i) { return static_cast<double>(static_cast<unsigned char>(bytes[at + i])); };
    std::vector<ColorStop> stops;
    for (std::size_t i = 0; i < 256; ++i)
        stops.push_back(ColorStop{double(i) / 255.0, toRgba(Channels{byte(i), byte(256 + i), byte(512 + i), 255.0})});
    return ColorMap(thinColorStops(stops), stemOf(fileName));
}

ColorMap parseLut(std::string_view bytes, std::string_view fileName) {
    if (isImageJBinary(bytes) && looksBinary(bytes)) return parseImageJ(bytes, fileName);
    return parseTable(bytes, fileName);
}

// --- ds9 / SAOimage .sao ----------------------------------------------------

ColorMap parseSao(std::string_view bytes, std::string_view fileName) {
    std::array<std::vector<std::pair<double, double>>, 4> channels;
    int channel = -1;
    const QList<QByteArray> text = lines(bytes);
    for (qsizetype i = 0; i < text.size(); ++i) {
        QByteArray line = text[i];
        if (line.isEmpty() || line.startsWith('#')) continue;
        const QByteArray upper = line.toUpper();
        static const std::array<const char*, 4> kNames{"RED:", "GREEN:", "BLUE:", "ALPHA:"};
        for (int c = 0; c < 4; ++c)
            if (upper.startsWith(kNames[std::size_t(c)])) {
                channel = c;
                line = line.mid(qsizetype(std::string_view(kNames[std::size_t(c)]).size()));
            }
        // (x, level) pairs, any number per line; other words (PSEUDOCOLOR, gamma) are skipped.
        for (qsizetype open = line.indexOf('('); open >= 0; open = line.indexOf('(', open + 1)) {
            const qsizetype close = line.indexOf(')', open);
            if (close < 0) bad(lineNo(i) + ": a '(' without its ')'");
            const QList<QByteArray> pair = line.mid(open + 1, close - open - 1).split(',');
            const auto x = pair.size() == 2 ? number(pair[0].trimmed()) : std::nullopt;
            const auto v = pair.size() == 2 ? number(pair[1].trimmed()) : std::nullopt;
            if (!x || !v) bad(lineNo(i) + ": expected (position, level) pairs");
            if (channel < 0) bad(lineNo(i) + ": a pair before RED:, GREEN: or BLUE:");
            channels[std::size_t(channel)].emplace_back(std::clamp(*x, 0.0, 1.0), std::clamp(*v, 0.0, 1.0) * 255.0);
        }
    }
    static const std::array<const char*, 3> kRequired{"RED:", "GREEN:", "BLUE:"};
    for (std::size_t c = 0; c < 3; ++c)
        if (channels[c].empty()) bad(std::string("no ") + kRequired[c] + " section with (position, level) pairs");
    if (channels[3].empty()) channels[3] = {{0.0, 255.0}};
    return ColorMap(dedupe(mergeChannels(std::move(channels))), stemOf(fileName));
}

// --- GMT .cpt ----------------------------------------------------------------

ColorMap parseCpt(std::string_view bytes, std::string_view fileName) {
    const QList<QByteArray> text = lines(bytes);
    std::vector<std::pair<double, Channels>> points;
    for (qsizetype i = 0; i < text.size(); ++i) {
        QByteArray line = text[i];
        if (line.startsWith('#')) {
            const QByteArray upper = line.toUpper();
            if (upper.contains("COLOR_MODEL") && (upper.contains("HSV") || upper.contains("CMYK")))
                bad("only RGB .cpt files are read, not HSV or CMYK ones");
            continue;
        }
        if (const qsizetype label = line.indexOf(';'); label >= 0) line = line.left(label);
        const QList<QByteArray> t = line.simplified().split(' ');
        if (line.simplified().isEmpty()) continue;
        if (t[0] == "B" || t[0] == "F" || t[0] == "N") continue;   // below, above, NaN: levels set the range

        qsizetype numeric = 0;
        while (numeric < t.size() && number(t[numeric])) ++numeric;
        const bool slashes = std::any_of(t.begin(), t.end(), [](const QByteArray& f) { return f.contains('/'); });
        // Without slashes a slice is z0 r g b z1 r g b (8 numbers) or z0 grey z1 grey (4).
        const qsizetype perColour = slashes ? 1 : (numeric >= 8 ? 3 : 1);
        if (!slashes && numeric != 4 && numeric < 8) {
            for (const QByteArray& f : t)
                if (!number(f) && !f.isEmpty() && std::isalpha(static_cast<unsigned char>(f[0])) && f != "L" &&
                    f != "U" && f != "B")
                    bad(lineNo(i) + ": colour names are not read; give r g b");
            if (std::any_of(t.begin() + 1, t.end(), [](const QByteArray& f) { return f.indexOf('-', 1) > 0; }))
                bad(lineNo(i) + ": h-s-v colours are not read; give r g b");
            bad(lineNo(i) + " is not a slice (z0 r g b z1 r g b)");
        }
        qsizetype at = 0;
        const auto readColour = [&]() -> Channels {
            if (at >= t.size()) bad(lineNo(i) + " is not a slice (z0 r g b z1 r g b)");
            Channels c{0.0, 0.0, 0.0, 255.0};
            if (t[at].contains('/')) {
                const QList<QByteArray> parts = t[at++].split('/');
                if (parts.size() != 3) bad(lineNo(i) + ": expected r/g/b");
                for (std::size_t k = 0; k < 3; ++k) {
                    const auto v = number(parts[qsizetype(k)]);
                    if (!v) bad(lineNo(i) + ": expected r/g/b");
                    c[k] = *v;
                }
            } else if (perColour == 3) {
                for (std::size_t k = 0; k < 3; ++k) {
                    const auto v = at < t.size() ? number(t[at++]) : std::nullopt;
                    if (!v) bad(lineNo(i) + " is not a slice (z0 r g b z1 r g b)");
                    c[k] = *v;
                }
            } else {
                const auto v = number(t[at++]);
                if (!v) bad(lineNo(i) + ": colour names are not read; give r g b");
                c[0] = c[1] = c[2] = *v;   // a grey level
            }
            for (std::size_t k = 0; k < 3; ++k)
                if (c[k] < 0.0 || c[k] > 255.0) bad(lineNo(i) + ": colour values must be 0–255");
            return c;
        };
        const auto readZ = [&]() -> double {
            const auto z = at < t.size() ? number(t[at++]) : std::nullopt;
            if (!z) bad(lineNo(i) + " is not a slice (z0 r g b z1 r g b)");
            return *z;
        };
        const double z0 = readZ();
        const Channels c0 = readColour();
        const double z1 = readZ();
        const Channels c1 = readColour();
        points.emplace_back(z0, c0);
        points.emplace_back(z1, c1);
    }
    if (points.empty()) bad("no colour slices (z0 r g b z1 r g b) in it");
    const auto [lo, hi] = std::minmax_element(points.begin(), points.end(),
                                              [](const auto& a, const auto& b) { return a.first < b.first; });
    const double z0 = lo->first, span = hi->first - lo->first;
    if (!(span > 0.0)) bad("its slices span no range of values");
    std::vector<ColorStop> stops;
    for (const auto& [z, c] : points) stops.push_back(ColorStop{(z - z0) / span, toRgba(c)});
    std::stable_sort(stops.begin(), stops.end(), [](const ColorStop& a, const ColorStop& b) { return a.position < b.position; });
    return ColorMap(thinColorStops(dedupe(std::move(stops))), stemOf(fileName));
}

// --- ParaView JSON ---------------------------------------------------------

std::vector<double> numbersOf(const QJsonValue& v, const char* what) {
    std::vector<double> out;
    for (const QJsonValue& e : v.toArray()) {
        if (!e.isDouble()) bad(std::string(what) + " holds something other than numbers");
        out.push_back(e.toDouble());
    }
    return out;
}

ColorMap parseParaView(std::string_view bytes, std::string_view fileName) {
    QJsonParseError error{};
    const QJsonDocument doc =
        QJsonDocument::fromJson(QByteArray(bytes.data(), static_cast<qsizetype>(bytes.size())), &error);
    if (doc.isNull()) bad("not valid JSON: " + error.errorString().toStdString());
    QJsonObject map;
    if (doc.isObject()) {
        map = doc.object();
    } else {
        for (const QJsonValue& v : doc.array())
            if (v.toObject().contains(QStringLiteral("RGBPoints"))) {
                map = v.toObject();
                break;
            }
    }
    if (!map.contains(QStringLiteral("RGBPoints"))) bad("no ParaView colour map (RGBPoints) in it");
    const std::vector<double> rgb = numbersOf(map.value(QStringLiteral("RGBPoints")), "RGBPoints");
    if (rgb.empty() || rgb.size() % 4 != 0) bad("RGBPoints must be x, r, g, b for each point");
    const std::vector<double> opacity = numbersOf(map.value(QStringLiteral("Points")), "Points");
    const std::size_t stride = opacity.size() % 4 == 0 ? 4 : 2;
    if (opacity.size() % stride != 0) bad("Points must be x, alpha, midpoint, sharpness for each point");
    for (std::size_t i = 0; i < rgb.size(); ++i)
        if (i % 4 != 0 && (rgb[i] < 0.0 || rgb[i] > 1.0)) bad("RGBPoints colours must be 0–1");
    for (std::size_t i = 1; i < opacity.size(); i += stride)
        if (opacity[i] < 0.0 || opacity[i] > 1.0) bad("Points alpha must be 0–1");

    // Positions: kept when they are within 0–1 already (as FVoyager saves
    // them), else rescaled from ParaView's data range to 0–1.
    double xMin = rgb[0], xMax = rgb[0];
    for (std::size_t i = 0; i < rgb.size(); i += 4) {
        xMin = std::min(xMin, rgb[i]);
        xMax = std::max(xMax, rgb[i]);
    }
    for (std::size_t i = 0; i < opacity.size(); i += stride) {
        xMin = std::min(xMin, opacity[i]);
        xMax = std::max(xMax, opacity[i]);
    }
    const bool rescale = xMin < 0.0 || xMax > 1.0;
    const auto position = [&](double x) { return rescale ? (xMax > xMin ? (x - xMin) / (xMax - xMin) : 0.0) : x; };

    std::vector<double> rgbX, alphaX;
    for (std::size_t i = 0; i < rgb.size(); i += 4) rgbX.push_back(rgb[i]);
    for (std::size_t i = 0; i < opacity.size(); i += stride) alphaX.push_back(opacity[i]);

    std::vector<ColorStop> stops;
    if (alphaX.empty() || alphaX == rgbX) {
        // One alpha per colour point (or none): paired as they are, so steps survive.
        for (std::size_t p = 0; p < rgbX.size(); ++p)
            stops.push_back(ColorStop{position(rgbX[p]),
                                      toRgba(Channels{rgb[4 * p + 1] * 255.0, rgb[4 * p + 2] * 255.0, rgb[4 * p + 3] * 255.0,
                                                      alphaX.empty() ? 255.0 : opacity[stride * p + 1] * 255.0})});
    } else {
        std::array<std::vector<std::pair<double, double>>, 4> channels;
        for (std::size_t p = 0; p < rgbX.size(); ++p)
            for (std::size_t k = 0; k < 3; ++k) channels[k].emplace_back(position(rgbX[p]), rgb[4 * p + 1 + k] * 255.0);
        for (std::size_t p = 0; p < alphaX.size(); ++p)
            channels[3].emplace_back(position(alphaX[p]), opacity[stride * p + 1] * 255.0);
        stops = mergeChannels(std::move(channels));
    }
    const QString name = map.value(QStringLiteral("Name")).toString();
    return ColorMap(std::move(stops), name.isEmpty() ? stemOf(fileName) : name.toStdString());
}

} // namespace

// --- public ------------------------------------------------------------------

std::vector<ColorStop> thinColorStops(const std::vector<ColorStop>& stops, double tolerance) {
    if (stops.size() <= 2) return stops;
    std::vector<bool> keep(stops.size(), false);
    const auto error = [&](std::size_t a, std::size_t b, std::size_t k) {
        const double span = stops[b].position - stops[a].position;
        const double f = span > 0.0 ? (stops[k].position - stops[a].position) / span : 0.0;
        const auto channel = [](const Rgba& c, int i) {
            return double(i == 0 ? c.r : i == 1 ? c.g : i == 2 ? c.b : c.a);
        };
        double worst = 0.0;
        for (int i = 0; i < 4; ++i) {
            const double lo = channel(stops[a].color, i), hi = channel(stops[b].color, i);
            worst = std::max(worst, std::abs(lo + (hi - lo) * f - channel(stops[k].color, i)));
        }
        return worst;
    };
    // Runs between steps (two stops at one position) are thinned on their own.
    std::size_t start = 0;
    for (std::size_t i = 0; i < stops.size(); ++i) {
        const bool runEnds = i + 1 == stops.size() || stops[i + 1].position == stops[i].position;
        if (!runEnds) continue;
        keep[start] = keep[i] = true;
        std::vector<std::pair<std::size_t, std::size_t>> pending{{start, i}};
        while (!pending.empty()) {
            const auto [a, b] = pending.back();
            pending.pop_back();
            if (b <= a + 1) continue;
            std::size_t worstAt = a;
            double worst = -1.0;
            for (std::size_t k = a + 1; k < b; ++k)
                if (const double e = error(a, b, k); e > worst) {
                    worst = e;
                    worstAt = k;
                }
            if (worst > tolerance) {
                keep[worstAt] = true;
                pending.emplace_back(a, worstAt);
                pending.emplace_back(worstAt, b);
            }
        }
        start = i + 1;
    }
    std::vector<ColorStop> out;
    for (std::size_t i = 0; i < stops.size(); ++i)
        if (keep[i]) out.push_back(stops[i]);
    return out;
}

ColorMap parseColorMap(std::string_view bytes, std::string_view fileName) {
    const std::string ext = extensionOf(fileName);
    if (ext == ".json") return parseParaView(bytes, fileName);
    if (ext == ".sao") return parseSao(bytes, fileName);
    if (ext == ".cpt") return parseCpt(bytes, fileName);
    if (ext == ".lut") return parseLut(bytes, fileName);
    if (ext == ".xml") bad("ParaView XML colour maps are not read yet; export the map from ParaView as JSON");
    if (ext == ".txt" || ext == ".csv" || ext == ".tsv" || ext == ".dat") return parseTable(bytes, fileName);

    // Unknown extension: by content.
    const auto first = std::find_if(bytes.begin(), bytes.end(), [](char c) { return !std::isspace(static_cast<unsigned char>(c)); });
    if (first != bytes.end() && (*first == '[' || *first == '{')) return parseParaView(bytes, fileName);
    if (QByteArray(bytes.data(), static_cast<qsizetype>(bytes.size())).toUpper().contains("PSEUDOCOLOR"))
        return parseSao(bytes, fileName);
    if (isImageJBinary(bytes) && looksBinary(bytes)) return parseImageJ(bytes, fileName);
    if (looksBinary(bytes)) bad("not a colour map file FVoyager reads (binary, and not an ImageJ LUT)");
    try {
        return parseTable(bytes, fileName);
    } catch (const std::invalid_argument& tableError) {
        try {
            return parseCpt(bytes, fileName);
        } catch (const std::invalid_argument&) {
            bad(std::string("not a colour map file FVoyager reads: ") + tableError.what());
        }
    }
}

ColorMap readColorMap(const std::filesystem::path& path) {
    QFile file(toQString(path));
    if (!file.open(QIODevice::ReadOnly))
        throw std::runtime_error("could not read " + path.string() + ": " + file.errorString().toStdString());
    if (file.size() > kMaxFileSize) bad(path.filename().string() + " is too large for a colour map");
    const QByteArray bytes = file.readAll();
    try {
        return parseColorMap(std::string_view(bytes.constData(), std::size_t(bytes.size())), path.filename().string());
    } catch (const std::invalid_argument& e) {
        bad(path.filename().string() + ": " + e.what());
    }
}

std::string colorMapJson(const ColorMap& map) {
    QJsonArray rgb, opacity;
    bool opaque = true;
    for (const ColorStop& s : map.stops()) {
        rgb.append(s.position);
        rgb.append(s.color.r / 255.0);
        rgb.append(s.color.g / 255.0);
        rgb.append(s.color.b / 255.0);
        opacity.append(s.position);
        opacity.append(s.color.a / 255.0);
        opacity.append(0.5);   // ParaView's midpoint and sharpness: linear
        opacity.append(0.0);
        opaque = opaque && s.color.a == 255;
    }
    QJsonObject o;
    o[QStringLiteral("Name")] = QString::fromStdString(map.name().empty() ? std::string("custom") : map.name());
    o[QStringLiteral("Creator")] = QStringLiteral("FVoyager");
    o[QStringLiteral("ColorSpace")] = QStringLiteral("RGB");
    o[QStringLiteral("RGBPoints")] = rgb;
    if (!opaque) o[QStringLiteral("Points")] = opacity;
    return QJsonDocument(QJsonArray{o}).toJson(QJsonDocument::Indented).toStdString();
}

void writeColorMap(const ColorMap& map, const std::filesystem::path& path) {
    QSaveFile file(toQString(path));
    const std::string json = colorMapJson(map);
    if (!file.open(QIODevice::WriteOnly) || file.write(json.data(), qint64(json.size())) != qint64(json.size()) ||
        !file.commit())
        throw std::runtime_error("could not write " + path.string() + ": " + file.errorString().toStdString());
}

} // namespace fv
