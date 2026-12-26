#include "fv/core/ProfileLayout.h"

#include "fv/core/Metadata.h"
#include "fv/core/Profile.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QStringList>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <stdexcept>
#include <utility>

namespace fv {

namespace {

[[noreturn]] void fail(const std::string& where, const std::string& what) {
    throw std::runtime_error(where + ": " + what);
}

QString qs(const char* s) { return QString::fromLatin1(s); }

bool isInteger(const QJsonValue& v) {
    if (!v.isDouble()) return false;
    const double d = v.toDouble();
    return std::isfinite(d) && std::floor(d) == d;
}

double number(const QJsonObject& o, const char* key, double fallback, const std::string& where) {
    const QJsonValue v = o.value(qs(key));
    if (v.isUndefined()) return fallback;
    if (!v.isDouble() || !std::isfinite(v.toDouble())) fail(where, std::string(key) + " must be a number");
    return v.toDouble();
}

long long integer(const QJsonObject& o, const char* key, long long fallback, const std::string& where) {
    const QJsonValue v = o.value(qs(key));
    if (v.isUndefined()) return fallback;
    if (!isInteger(v)) fail(where, std::string(key) + " must be a whole number");
    return static_cast<long long>(v.toDouble());
}

std::array<long long, 2> twoInts(const QJsonObject& o, const char* key, std::array<long long, 2> fallback,
                              const std::string& where) {
    const QJsonValue v = o.value(qs(key));
    if (v.isUndefined()) return fallback;
    const QJsonArray a = v.toArray();
    if (!v.isArray() || a.size() != 2 || !isInteger(a[0]) || !isInteger(a[1]))
        fail(where, std::string(key) + " must be two whole numbers");
    return {static_cast<long long>(a[0].toDouble()), static_cast<long long>(a[1].toDouble())};
}

/// A FITS (or plain) boolean: T, F, true, false, 1, 0, yes, no.
std::optional<bool> asBool(const QString& s) {
    const QString v = s.trimmed().toLower();
    if (v == QLatin1String("t") || v == QLatin1String("true") || v == QLatin1String("1") || v == QLatin1String("y") ||
        v == QLatin1String("yes"))
        return true;
    if (v == QLatin1String("f") || v == QLatin1String("false") || v == QLatin1String("0") || v == QLatin1String("n") ||
        v == QLatin1String("no"))
        return false;
    return std::nullopt;
}

std::optional<long long> asInteger(const QString& s) {
    bool ok = false;
    const long long v = s.trimmed().toLongLong(&ok);
    return ok ? std::optional<long long>(v) : std::nullopt;
}

} // namespace

HeaderTemplate::HeaderTemplate(const QString& text) {
    auto bad = [](const char* what) { throw std::invalid_argument(what); };
    if (text.trimmed().isEmpty()) bad("is empty");
    qsizetype i = 0;
    while (i < text.size()) {
        if (text[i] == u'}') bad("has unbalanced braces");
        if (text[i] != u'{') {
            if (segments_.empty() || segments_.back().placeholder) segments_.push_back({});
            segments_.back().text += text[i++];
            continue;
        }
        const qsizetype end = text.indexOf(u'}', i + 1);
        if (end < 0 || text.mid(i + 1, end - i - 1).contains(u'{')) bad("has unbalanced braces");
        const QString inner = text.mid(i + 1, end - i - 1);
        const qsizetype colon = inner.indexOf(u':');
        Segment seg;
        seg.placeholder = true;
        seg.text = (colon < 0 ? inner : inner.left(colon)).trimmed();
        if (seg.text.isEmpty()) bad("has a placeholder without a keyword");
        seg.parts = 1;
        if (colon >= 0) {
            const QString glob = inner.mid(colon + 1).trimmed();
            if (glob.isEmpty()) bad("has an empty glob after ':'");
            QString re;
            seg.parts = 0;
            for (QChar c : glob) {
                if (c == u'*') {
                    re += QStringLiteral("(.*)");
                    ++seg.parts;
                } else if (c == u'?') {
                    re += u'.';
                } else {
                    re += QRegularExpression::escape(QString(c));
                }
            }
            seg.glob = QRegularExpression(QRegularExpression::anchoredPattern(re),
                                          QRegularExpression::CaseInsensitiveOption);
            if (seg.parts == 0) bad("has a glob without '*': nothing to take");
        }
        parts_ += seg.parts;
        segments_.push_back(std::move(seg));
        i = end + 1;
    }
    if (parts_ == 0) bad("has no {KEYWORD} placeholder");
}

std::optional<HeaderTemplate::Expanded> HeaderTemplate::expand(const Metadata* header, const Metadata* primary) const {
    Expanded out;
    for (const Segment& seg : segments_) {
        if (!seg.placeholder) {
            out.text += seg.text;
            continue;
        }
        const std::string keyword = seg.text.toStdString();
        std::optional<std::string> value;
        if (header) value = header->value(keyword);
        if (!value && primary) value = primary->value(keyword);
        if (!value) return std::nullopt;
        const QString v = QString::fromStdString(*value).trimmed();
        if (seg.glob.pattern().isEmpty()) {   // {KEYWORD}: the whole value
            out.parts << v;
            out.text += v;
            continue;
        }
        const QRegularExpressionMatch m = seg.glob.match(v);
        if (!m.hasMatch()) return std::nullopt;
        for (int k = 1; k <= seg.parts; ++k) {
            const QString part = m.captured(k).trimmed();
            out.parts << part;
            out.text += part;
        }
    }
    out.text = out.text.trimmed();
    return out;
}

bool ProfileLayout::hasLayout(const Profile& profile) {
    return !profile.part(qs("layout")).value(qs("detectors")).toObject().isEmpty();
}

ProfileLayout::ProfileLayout(const Profile& profile) : name_(profile.name().empty() ? profile.id() : profile.name()) {
    const std::string where = profile.id() + ": layout";
    const QJsonObject layout = profile.part(qs("layout"));
    const QJsonObject types = profile.part(qs("detector_types"));

    auto readKey = [](const QJsonValue& v, const std::string& at) {
        if (!v.isString())
            fail(at, "must be a template such as \"{EXTNAME:AMP*}\" (the table form with a pattern is gone)");
        try {
            return HeaderTemplate(v.toString());
        } catch (const std::invalid_argument& e) {
            fail(at, e.what());
        }
    };

    if (layout.contains(qs("key"))) {
        if (layout.contains(qs("detector")) || layout.contains(qs("output")))
            fail(where, "key cannot be given with detector or output");
        both_ = readKey(layout.value(qs("key")), where + ".key");
        if (both_->parts() != 2) fail(where + ".key", "needs two parts: two placeholders, or two '*'s");
    } else if (layout.contains(qs("detector"))) {
        detectorKey_ = readKey(layout.value(qs("detector")), where + ".detector");
        if (layout.contains(qs("output"))) outputKey_ = readKey(layout.value(qs("output")), where + ".output");
    } else {
        fail(where, "needs detector (or key) to name each source's detector");
    }

    auto readFlag = [](const QJsonValue& v, const std::string& at) {
        Flag flag;
        if (v.isBool()) {
            flag.fixed = v.toBool();
        } else if (v.isString()) {
            flag.keyword = v.toString().trimmed().remove(u'{').remove(u'}');
        } else if (v.isObject()) {
            const QJsonObject o = v.toObject();
            if (!o.value(qs("keyword")).isString()) fail(at, "needs keyword");
            flag.keyword = o.value(qs("keyword")).toString().trimmed();
            if (o.contains(qs("is"))) {
                if (!o.value(qs("is")).isBool()) fail(at, "is must be true or false");
                flag.is = o.value(qs("is")).toBool();
            }
            if (o.contains(qs("default"))) {
                if (!o.value(qs("default")).isBool()) fail(at, "default must be true or false");
                flag.fallback = o.value(qs("default")).toBool();
            }
        } else {
            fail(at, "must be true, false, a keyword or { keyword, is, default }");
        }
        if (!v.isBool() && flag.keyword.isEmpty()) fail(at, "names no keyword");
        return flag;
    };
    if (layout.contains(qs("columns_reversed")))
        columnsReversed_ = readFlag(layout.value(qs("columns_reversed")), where + ".columns_reversed");
    if (layout.contains(qs("rows_reversed")))
        rowsReversed_ = readFlag(layout.value(qs("rows_reversed")), where + ".rows_reversed");

    if (layout.contains(qs("exclude"))) {
        const QJsonValue v = layout.value(qs("exclude"));
        if (!v.isArray()) fail(where, "exclude must be a list of EXTNAME patterns");
        for (const QJsonValue& g : v.toArray()) {
            if (!g.isString()) fail(where, "exclude must be a list of EXTNAME patterns");
            exclude_.push_back(QRegularExpression::fromWildcard(g.toString().trimmed(), Qt::CaseInsensitive));
        }
    }

    auto readType = [&](const std::string& typeName) {
        const std::string at = profile.id() + ": detector_types." + typeName;
        const QJsonValue v = types.value(QString::fromStdString(typeName));
        if (!v.isObject()) fail(at, "must be a table");
        const QJsonObject o = v.toObject();
        Type t;
        if (!o.contains(qs("size"))) fail(at, "needs size = [width, height]");
        const auto size = twoInts(o, "size", {0, 0}, at);
        if (size[0] <= 0 || size[1] <= 0) fail(at, "size must be positive");
        t.width = size[0];
        t.height = size[1];
        t.pitchUm = number(o, "pitch_um", 0.0, at);
        if (t.pitchUm <= 0.0) fail(at, "needs pitch_um > 0");
        // The fast axis: the type's, unless an output gives its own.
        auto fastAxis = [](const QJsonObject& from, bool otherwise, const std::string& place) {
            const QJsonValue given = from.value(qs("fast_axis"));
            if (given.isUndefined()) return otherwise;
            const QString axis = given.toString().trimmed().toLower();
            if (axis != QLatin1String("x") && axis != QLatin1String("y")) fail(place, "fast_axis must be \"x\" or \"y\"");
            return axis == QLatin1String("y");
        };
        const bool fastAlongY = fastAxis(o, false, at);
        const QJsonValue outs = o.value(qs("outputs"));
        if (!outs.isUndefined() && !outs.isObject()) fail(at, "outputs must be a table keyed by output name");
        const QJsonObject outputs = outs.toObject();
        for (auto it = outputs.begin(); it != outputs.end(); ++it) {
            const std::string ow = at + ".outputs." + it.key().toStdString();
            if (!it.value().isObject()) fail(ow, "must be a table");
            const QJsonObject oo = it.value().toObject();
            Output out;
            const auto columns = twoInts(oo, "columns", {0, t.width - 1}, ow);
            const auto rows = twoInts(oo, "rows", {0, t.height - 1}, ow);
            if (columns[0] < 0 || columns[0] > columns[1] || columns[1] >= t.width)
                fail(ow, "columns must lie within 0.." + std::to_string(t.width - 1) + ", in order");
            if (rows[0] < 0 || rows[0] > rows[1] || rows[1] >= t.height)
                fail(ow, "rows must lie within 0.." + std::to_string(t.height - 1) + ", in order");
            out.c0 = columns[0];
            out.c1 = columns[1];
            out.r0 = rows[0];
            out.r1 = rows[1];
            const QJsonValue corner = oo.value(qs("corner"));
            if (!corner.isUndefined()) {
                const QString c = corner.toString().trimmed().toLower();
                if (c == QLatin1String("bottom-left")) {
                } else if (c == QLatin1String("bottom-right")) {
                    out.right = true;
                } else if (c == QLatin1String("top-left")) {
                    out.top = true;
                } else if (c == QLatin1String("top-right")) {
                    out.right = out.top = true;
                } else {
                    fail(ow, "corner must be bottom-left, bottom-right, top-left or top-right");
                }
            }
            out.fastAlongY = fastAxis(oo, fastAlongY, ow);
            out.serialPrescan = integer(oo, "serial_prescan", 0, ow);
            out.parallelPrescan = integer(oo, "parallel_prescan", 0, ow);
            if (out.serialPrescan < 0 || out.parallelPrescan < 0) fail(ow, "prescans cannot be negative");
            if (oo.contains(qs("columns_reversed")))
                out.columnsReversed = readFlag(oo.value(qs("columns_reversed")), ow + ".columns_reversed");
            if (oo.contains(qs("rows_reversed")))
                out.rowsReversed = readFlag(oo.value(qs("rows_reversed")), ow + ".rows_reversed");
            t.outputs[it.key().toStdString()] = out;
        }
        return t;
    };

    const QJsonValue dv = layout.value(qs("detectors"));
    if (!dv.isObject() || dv.toObject().isEmpty()) fail(where, "needs [layout.detectors]");
    const QJsonObject detectors = dv.toObject();
    for (auto it = detectors.begin(); it != detectors.end(); ++it) {
        const std::string dw = where + ".detectors." + it.key().toStdString();
        if (!it.value().isObject()) fail(dw, "must be a table");
        const QJsonObject o = it.value().toObject();
        Detector d;
        if (!o.value(qs("type")).isString()) fail(dw, "needs type");
        d.type = o.value(qs("type")).toString().toStdString();
        if (!types.contains(QString::fromStdString(d.type)))
            fail(dw, "type \"" + d.type + "\" is not defined");
        d.xMm = number(o, "x_mm", 0.0, dw);
        d.yMm = number(o, "y_mm", 0.0, dw);
        d.turns = static_cast<int>(((integer(o, "turns", 0, dw) % 4) + 4) % 4);
        if (!types_.count(d.type)) types_[d.type] = readType(d.type);
        detectors_[it.key().toStdString()] = d;
    }

    if (layout.contains(qs("pitch_um"))) {
        pitchUm_ = number(layout, "pitch_um", 0.0, where);
        if (pitchUm_ <= 0.0) fail(where, "pitch_um must be positive");
    } else {
        pitchUm_ = types_.begin()->second.pitchUm;
        for (const auto& [typeName, t] : types_)
            if (t.pitchUm != pitchUm_) fail(where, "needs pitch_um: its detector types' pitches differ");
    }
}

bool ProfileLayout::excluded(const LayoutInput& input) const {
    if (exclude_.empty() || !input.header) return false;
    const auto extName = input.header->value("EXTNAME");
    if (!extName) return false;
    const QString name = QString::fromStdString(*extName).trimmed();
    return std::any_of(exclude_.begin(), exclude_.end(),
                       [&](const QRegularExpression& re) { return re.match(name).hasMatch(); });
}

std::optional<ProfileLayout::Slot> ProfileLayout::slot(const LayoutInput& input) const {
    std::optional<QString> detector, output;
    if (both_) {
        const auto e = both_->expand(input.header, input.primary);
        if (!e || e->parts.size() != 2) return std::nullopt;
        detector = e->parts.at(0);
        output = e->parts.at(1);
    } else {
        const auto e = detectorKey_->expand(input.header, input.primary);
        if (!e || e->text.isEmpty()) return std::nullopt;
        detector = e->text;
        if (outputKey_)
            if (const auto out = outputKey_->expand(input.header, input.primary); out && !out->text.isEmpty()) output = out->text;
    }

    // The detector by its name, else by number ("05" is detector 5).
    auto d = detectors_.find(detector->toStdString());
    if (d == detectors_.end()) {
        if (const auto n = asInteger(*detector))
            d = std::find_if(detectors_.begin(), detectors_.end(), [&](const auto& entry) {
                return asInteger(QString::fromStdString(entry.first)) == n;
            });
    }
    if (d == detectors_.end()) return std::nullopt;

    Slot result{d->first, {}};
    const Type& type = types_.at(d->second.type);
    if (type.outputs.empty()) return result;
    if (!output) return std::nullopt;
    auto o = type.outputs.find(output->toStdString());
    if (o == type.outputs.end())
        o = std::find_if(type.outputs.begin(), type.outputs.end(), [&](const auto& entry) {
            return QString::fromStdString(entry.first).compare(*output, Qt::CaseInsensitive) == 0;
        });
    if (o == type.outputs.end()) return std::nullopt;
    result.output = o->first;
    return result;
}

std::optional<Placement> ProfileLayout::placement(const LayoutInput& input) const {
    if (excluded(input)) return std::nullopt;
    const auto at = slot(input);
    if (!at) return std::nullopt;
    return placeOne(input, *at, nullptr);
}

ProfileLayout::Output ProfileLayout::outputFor(const Slot& at) const {
    const Type& t = types_.at(detectors_.at(at.detector).type);
    if (!t.outputs.empty()) return t.outputs.at(at.output);
    Output whole;
    whole.c1 = t.width - 1;
    whole.r1 = t.height - 1;
    return whole;
}

double ProfileLayout::originPx(double mm, double scale) const {
    // A footprint whose lower-left edge is at mm has its first pixel's
    // centre at mm / pitch + (0.5 s - 0.5); with the reference pitch,
    // rounded to a whole frame pixel so the image stays on the pixel grid.
    const double px = mm * 1000.0 / pitchUm_;
    return std::abs(scale - 1.0) < 1e-9 ? std::round(px) : px + 0.5 * scale - 0.5;
}

std::vector<ProfileLayout::Spread> ProfileLayout::spreads(const std::vector<LayoutInput>& inputs,
                                                          const std::vector<std::optional<Slot>>& where) const {
    // Within a detector: the outputs' column ranges (and row ranges) are
    // bands, in order; each band grows by the most any of its outputs
    // stores beyond its image area on either side, and later bands move
    // along by what earlier ones grew.
    using Range = std::pair<long long, long long>;
    using Extra = std::pair<long long, long long>;   // before, after
    struct Growth {
        std::map<Range, Extra> x, y;
    };
    std::map<std::string, Growth> growth;
    auto widen = [](Extra& e, long long before, long long after) {
        e.first = std::max(e.first, before);
        e.second = std::max(e.second, after);
    };
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        if (!where[i]) continue;
        const Output o = outputFor(*where[i]);
        const long long w = static_cast<long long>(inputs[i].width);
        const long long h = static_cast<long long>(inputs[i].height);
        const long long farX = std::max(0LL, w - o.prescanX() - (o.c1 - o.c0 + 1));
        const long long farY = std::max(0LL, h - o.prescanY() - (o.r1 - o.r0 + 1));
        Growth& g = growth[where[i]->detector];
        widen(g.x[{o.c0, o.c1}], o.right ? farX : o.prescanX(), o.right ? o.prescanX() : farX);
        widen(g.y[{o.r0, o.r1}], o.top ? farY : o.prescanY(), o.top ? o.prescanY() : farY);
    }
    struct Moved {
        std::map<Range, long long> x, y;
        long long grownX = 0, grownY = 0;
    };
    std::map<std::string, Moved> moved;
    for (const auto& [name, g] : growth) {
        Moved& m = moved[name];
        for (const auto& [band, extra] : g.x) {
            m.x[band] = m.grownX + extra.first;
            m.grownX += extra.first + extra.second;
        }
        for (const auto& [band, extra] : g.y) {
            m.y[band] = m.grownY + extra.first;
            m.grownY += extra.first + extra.second;
        }
    }

    // On the focal plane: detectors in order of their origin move along by
    // what the detectors before them grew (the most in each column or row).
    std::map<double, double> columns, rows;   // origin -> growth, in frame pixels
    for (const auto& [name, m] : moved) {
        const Detector& d = detectors_.at(name);
        const double s = types_.at(d.type).pitchUm / pitchUm_;
        const bool quarter = d.turns % 2 != 0;
        double& gx = columns[originPx(d.xMm, s)];
        double& gy = rows[originPx(d.yMm, s)];
        gx = std::max(gx, static_cast<double>(quarter ? m.grownY : m.grownX) * s);
        gy = std::max(gy, static_cast<double>(quarter ? m.grownX : m.grownY) * s);
    }
    auto cumulative = [](std::map<double, double>& groups) {
        double total = 0.0;
        for (auto& [origin, grown] : groups) total += std::exchange(grown, total);
    };
    cumulative(columns);
    cumulative(rows);

    std::vector<Spread> result(inputs.size());
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        if (!where[i]) continue;
        const Output o = outputFor(*where[i]);
        const Detector& d = detectors_.at(where[i]->detector);
        const Type& t = types_.at(d.type);
        const double s = t.pitchUm / pitchUm_;
        const Moved& m = moved.at(where[i]->detector);
        result[i] = {static_cast<double>(m.x.at({o.c0, o.c1})), static_cast<double>(m.y.at({o.r0, o.r1})),
                     t.width + m.grownX, t.height + m.grownY, columns.at(originPx(d.xMm, s)),
                     rows.at(originPx(d.yMm, s))};
    }
    return result;
}

std::optional<Placement> ProfileLayout::placeOne(const LayoutInput& input, const Slot& at, const Spread* spread) const {
    const Detector& d = detectors_.at(at.detector);
    const Type& t = types_.at(d.type);
    const Output o = outputFor(at);

    // Whether the source stores an axis against readout order.
    auto holds = [&](const Flag& flag) -> std::optional<bool> {
        if (flag.keyword.isEmpty()) return flag.fixed;
        const std::string keyword = flag.keyword.toStdString();
        std::optional<std::string> value;
        if (input.header) value = input.header->value(keyword);
        if (!value && input.primary) value = input.primary->value(keyword);
        if (!value) return flag.fallback;
        const std::optional<bool> b = asBool(QString::fromStdString(*value));
        if (!b) return std::nullopt;
        return *b == flag.is;
    };
    const std::optional<bool> reverseX = holds(o.columnsReversed.value_or(columnsReversed_));
    const std::optional<bool> reverseY = holds(o.rowsReversed.value_or(rowsReversed_));
    if (!reverseX || !reverseY) return std::nullopt;

    // The output's pixels in readout order, after its prescans; then in the
    // source, which may store an axis the other way round.
    const long long width = static_cast<long long>(input.width);
    const long long height = static_cast<long long>(input.height);
    PixelRect crop{o.prescanX(), o.prescanX() + (o.c1 - o.c0), o.prescanY(),
                   o.prescanY() + (o.r1 - o.r0)};
    if (crop.x1 >= width || crop.y1 >= height) return std::nullopt;
    if (*reverseX) crop = {width - 1 - crop.x1, width - 1 - crop.x0, crop.y0, crop.y1};
    if (*reverseY) crop = {crop.x0, crop.x1, height - 1 - crop.y1, height - 1 - crop.y0};
    const Affine2D toReadout{*reverseX ? -1.0 : 1.0, 0.0, 0.0, *reverseY ? -1.0 : 1.0,
                             *reverseX ? static_cast<double>(width - 1) : 0.0,
                             *reverseY ? static_cast<double>(height - 1) : 0.0};

    // Source pixels -> the detector's own pixels: the first data pixel is
    // the one at the readout corner.
    const double sx = o.right ? -1.0 : 1.0;
    const double sy = o.top ? -1.0 : 1.0;
    const Affine2D toDetector{sx,
                              0.0,
                              0.0,
                              sy,
                              static_cast<double>(o.right ? o.c1 : o.c0) - sx * static_cast<double>(o.prescanX()) +
                                  (spread ? spread->dx : 0.0),
                              static_cast<double>(o.top ? o.r1 : o.r0) - sy * static_cast<double>(o.prescanY()) +
                                  (spread ? spread->dy : 0.0)};

    // Quarter turns anticlockwise, keeping the footprint's lower left at 0.
    const double w = static_cast<double>((spread ? spread->width : t.width) - 1);
    const double h = static_cast<double>((spread ? spread->height : t.height) - 1);
    Affine2D turn;
    switch (d.turns) {
    case 1: turn = {0.0, -1.0, 1.0, 0.0, h, 0.0}; break;
    case 2: turn = {-1.0, 0.0, 0.0, -1.0, w, h}; break;
    case 3: turn = {0.0, 1.0, -1.0, 0.0, 0.0, w}; break;
    default: break;
    }

    // Into the focal plane, in frame pixels of pitchUm_ (see originPx);
    // not trimmed, moved along so the grown detectors do not overlap.
    const double s = t.pitchUm / pitchUm_;
    const bool reference = std::abs(s - 1.0) < 1e-9;
    const Affine2D toPlane{reference ? 1.0 : s,
                           0.0,
                           0.0,
                           reference ? 1.0 : s,
                           originPx(d.xMm, s) + (spread ? spread->planeX : 0.0),
                           originPx(d.yMm, s) + (spread ? spread->planeY : 0.0)};

    Placement p;
    p.toFrame = toPlane * turn * toDetector * toReadout;
    if (!spread) p.crop = crop;
    if (!t.outputs.empty()) {
        const long long nx = o.c1 - o.c0 + 1, ny = o.r1 - o.r0 + 1;
        p.scan = ScanOrder{*reverseX, *reverseY, o.fastAlongY};
        p.ccd = CcdSections{o.serialPrescan, o.parallelPrescan, o.fastAlongY ? ny : nx, o.fastAlongY ? nx : ny};
    }
    return p;
}

std::optional<std::vector<Placement>> ProfileLayout::place(const std::vector<LayoutInput>& inputs) const {
    if (inputs.empty() || detectors_.empty()) return std::nullopt;
    std::vector<Placement> placements(inputs.size());
    std::vector<bool> aside(inputs.size(), false);
    std::vector<std::optional<Slot>> where(inputs.size());
    bool any = false;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        if (excluded(inputs[i])) {
            aside[i] = true;
            continue;
        }
        where[i] = slot(inputs[i]);
        if (!where[i]) return std::nullopt;
        any = true;
    }
    if (!any) return std::nullopt;
    const std::vector<Spread> spread = trimmed_ ? std::vector<Spread>() : spreads(inputs, where);

    double maxX = -std::numeric_limits<double>::infinity();
    double minY = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        if (aside[i]) continue;
        auto p = placeOne(inputs[i], *where[i], trimmed_ ? nullptr : &spread[i]);
        if (!p) return std::nullopt;
        const PixelRect c = p->crop.value_or(PixelRect{0, static_cast<long long>(inputs[i].width) - 1, 0,
                                                       static_cast<long long>(inputs[i].height) - 1});
        for (const auto& [x, y] : {std::pair{c.x0 - 0.5, c.y0 - 0.5}, std::pair{c.x1 + 0.5, c.y0 - 0.5},
                                   std::pair{c.x0 - 0.5, c.y1 + 0.5}, std::pair{c.x1 + 0.5, c.y1 + 0.5}}) {
            const auto [fx, fy] = p->toFrame.apply(x, y);
            maxX = std::max(maxX, fx);
            minY = std::min(minY, fy);
        }
        placements[i] = *p;
    }

    // Sources that are no part of the focal plane go to its right, bottom up.
    constexpr double kGap = 64.0;
    double y = minY + 0.5;
    for (std::size_t i = 0; i < inputs.size(); ++i) {
        if (!aside[i]) continue;
        placements[i].toFrame = Affine2D::translation(std::round(maxX + kGap + 0.5), std::round(y));
        y += static_cast<double>(inputs[i].height) + kGap;
    }
    return placements;
}

ProfileWorld profileWorld(const Profile& profile) {
    const std::string where = profile.id() + ": world";
    const QJsonObject world = profile.part(qs("world"));
    ProfileWorld result;
    if (world.contains(qs("use_header"))) {
        if (!world.value(qs("use_header")).isBool()) fail(where, "use_header must be true or false");
        result.useHeader = world.value(qs("use_header")).toBool();
    }
    const auto names = [&](LinearWorld& map) {
        if (!world.contains(qs("names"))) return;
        const QJsonArray n = world.value(qs("names")).toArray();
        if (n.size() != 2 || !n[0].isString() || !n[1].isString()) fail(where, "names must be two strings");
        map.nameX = n[0].toString().toStdString();
        map.nameY = n[1].toString().toStdString();
    };
    if (world.contains(qs("scale")) || world.contains(qs("offset"))) {
        const auto pair = [&](const char* key, double fallback) {
            if (!world.contains(qs(key))) return std::array<double, 2>{fallback, fallback};
            const QJsonArray a = world.value(qs(key)).toArray();
            if (a.size() != 2 || !a[0].isDouble() || !a[1].isDouble())
                fail(where, std::string(key) + " must be two numbers, for x and y");
            return std::array<double, 2>{a[0].toDouble(), a[1].toDouble()};
        };
        LinearWorld map;
        const auto scale = pair("scale", 1.0), offset = pair("offset", 0.0);
        map.scaleX = scale[0];
        map.scaleY = scale[1];
        map.offsetX = offset[0];
        map.offsetY = offset[1];
        if (world.contains(qs("unit"))) {
            if (!world.value(qs("unit")).isString()) fail(where, "unit must be text");
            map.unit = world.value(qs("unit")).toString().trimmed().toStdString();
        }
        names(map);
        if (!map.valid()) fail(where, "scale must be two non-zero numbers");
        result.map = map;
        result.fixed = true;
        return result;
    }
    if (!ProfileLayout::hasLayout(profile)) return result;

    const ProfileLayout layout(profile);
    LinearWorld map;
    map.unit = "mm";
    double perMm = 1.0;
    if (world.contains(qs("unit"))) {
        const QString unit = world.value(qs("unit")).toString().trimmed();
        if (unit == QLatin1String("mm")) {
        } else if (unit == QLatin1String("um") || unit == QStringLiteral("µm")) {
            perMm = 1000.0;
            map.unit = "µm";
        } else {
            fail(where, "unit must be \"mm\" or \"um\"");
        }
    }
    names(map);
    // Frame pixel centre k is at (k + 0.5) pitch: see ProfileLayout::placeOne.
    const double pitch = layout.pitchUm() / 1000.0 * perMm;
    map.scaleX = map.scaleY = pitch;
    map.offsetX = map.offsetY = 0.5 * pitch;
    result.map = map;
    return result;
}

QJsonObject draftProfile(const ProfileDraft& draft) {
    QJsonObject out;
    out.insert(qs("version"), Profile::kVersion);
    out.insert(qs("id"), QString::fromStdString(draft.id));
    if (!draft.name.empty()) out.insert(qs("name"), QString::fromStdString(draft.name));
    if (!draft.description.empty()) out.insert(qs("description"), QString::fromStdString(draft.description));
    if (!draft.match.isEmpty()) out.insert(qs("match"), draft.match);
    if (draft.base) {
        static const QStringList own{qs("version"), qs("id"), qs("name"), qs("description"), qs("match"), qs("defaults")};
        const QJsonObject& data = draft.base->data();
        for (auto it = data.begin(); it != data.end(); ++it)
            if (!own.contains(it.key())) out.insert(it.key(), it.value());
    }
    if (draft.defaults) {
        const QJsonObject defaults = ProfileDefaults::toJson(*draft.defaults);
        if (!defaults.isEmpty()) out.insert(qs("defaults"), defaults);
    }
    if (draft.world) {
        const LinearWorld& m = *draft.world;
        QJsonObject world = out.value(qs("world")).toObject();
        world.insert(qs("scale"), QJsonArray{m.scaleX, m.scaleY});
        world.insert(qs("offset"), QJsonArray{m.offsetX, m.offsetY});
        world.remove(qs("unit"));
        if (!m.unit.empty()) world.insert(qs("unit"), QString::fromStdString(m.unit));
        world.insert(qs("names"), QJsonArray{QString::fromStdString(m.nameX), QString::fromStdString(m.nameY)});
        out.insert(qs("world"), world);
    }
    return out;
}

std::optional<ProfileSections> ProfileSections::of(const Profile& profile) {
    const QJsonValue v = profile.data().value(qs("sections"));
    if (v.isUndefined()) return std::nullopt;
    const std::string where = profile.id() + ": sections";
    if (!v.isObject()) fail(where, "must be a table");
    const QJsonObject sections = v.toObject();
    for (auto it = sections.begin(); it != sections.end(); ++it)
        if (it.key() != qs("ignore")) fail(where, "unknown setting \"" + it.key().toStdString() + "\" (ignore)");
    const QJsonValue ignore = sections.value(qs("ignore"));
    const std::string what = "must be a list of header keywords such as [\"BIASSEC\"]";
    if (!ignore.isArray()) fail(where + ".ignore", what);
    ProfileSections out;
    for (const QJsonValue& k : ignore.toArray()) {
        const QString keyword = k.toString().trimmed().toUpper();
        if (keyword.isEmpty()) fail(where + ".ignore", what);
        out.ignore.push_back(keyword.toStdString());
    }
    return out;
}

std::optional<ProfileLabels> ProfileLabels::of(const Profile& profile) {
    const QJsonValue v = profile.data().value(qs("labels"));
    if (v.isUndefined()) return std::nullopt;
    const std::string where = profile.id() + ": labels";
    if (!v.isObject()) fail(where, "must be a table");
    const QJsonObject labels = v.toObject();
    for (auto it = labels.begin(); it != labels.end(); ++it)
        if (it.key() != qs("layer")) fail(where, "unknown setting \"" + it.key().toStdString() + "\" (layer)");
    const QJsonValue layer = labels.value(qs("layer"));
    if (!layer.isString()) fail(where + ".layer", "must be a template such as \"{DTU_POS}{EXTNAME:AMP*}\"");
    try {
        return ProfileLabels{HeaderTemplate(layer.toString())};
    } catch (const std::invalid_argument& e) {
        fail(where + ".layer", e.what());
    }
}

std::optional<std::string> ProfileLabels::layerLabel(const Metadata* header, const Metadata* primary) const {
    const auto e = layer.expand(header, primary);
    if (!e || e->text.isEmpty()) return std::nullopt;
    return e->text.toStdString();
}

std::optional<ProfileGroup> ProfileGroup::of(const Profile& profile) {
    const QJsonObject group = profile.part(qs("group"));
    if (group.isEmpty()) return std::nullopt;
    const std::string where = profile.id() + ": group";
    ProfileGroup out;
    for (auto it = group.begin(); it != group.end(); ++it)
        if (it.key() != qs("files") && it.key() != qs("same"))
            fail(where, "unknown setting \"" + it.key().toStdString() + "\" (files, same)");
    if (group.contains(qs("files"))) {
        if (!group.value(qs("files")).isString() || group.value(qs("files")).toString().trimmed().isEmpty())
            fail(where, "files must be a file-name glob");
        out.files = group.value(qs("files")).toString().trimmed();
    }
    const QJsonValue same = group.value(qs("same"));
    if (!same.isArray() || same.toArray().isEmpty()) fail(where, "same must list the primary-header keywords files share");
    for (const QJsonValue& k : same.toArray()) {
        if (!k.isString() || k.toString().trimmed().isEmpty()) fail(where, "same must list keyword names");
        out.same.push_back(k.toString().trimmed().toUpper().toStdString());
    }
    return out;
}

std::vector<std::filesystem::path> ProfileGroup::members(
    const std::filesystem::path& file,
    const std::function<std::optional<Metadata>(const std::filesystem::path&)>& readPrimary) const {
    namespace fs = std::filesystem;
    const std::optional<Metadata> mine = readPrimary(file);
    if (!mine) return {file};
    std::vector<std::optional<std::string>> wanted;
    for (const std::string& k : same) wanted.push_back(mine->value(k));
    if (std::any_of(wanted.begin(), wanted.end(), [](const auto& v) { return !v; })) return {file};

    std::vector<QRegularExpression> globs;
    const QStringList patterns = files.isEmpty()
                                     ? QStringList{qs("*.fits"), qs("*.fit"), qs("*.fts"), qs("*.fits.gz"), qs("*.fits.fz"),
                                                   qs("*.fz")}
                                     : QStringList{files};
    for (const QString& g : patterns)
        globs.push_back(QRegularExpression(QRegularExpression::wildcardToRegularExpression(g),
                                           QRegularExpression::CaseInsensitiveOption));
    const auto trimmed = [](const std::string& v) { return QString::fromStdString(v).trimmed(); };

    std::vector<fs::path> out;
    std::error_code error;
    const fs::path folder = file.parent_path().empty() ? fs::path(".") : file.parent_path();
    for (const fs::directory_entry& entry : fs::directory_iterator(folder, error)) {
        std::error_code e;
        if (!entry.is_regular_file(e)) continue;
        const QString name = QString::fromStdU16String(entry.path().filename().u16string());
        if (!std::any_of(globs.begin(), globs.end(), [&](const QRegularExpression& re) { return re.match(name).hasMatch(); }))
            continue;
        if (fs::equivalent(entry.path(), file, e)) {
            out.push_back(file);
            continue;
        }
        const std::optional<Metadata> theirs = readPrimary(entry.path());
        if (!theirs) continue;
        bool together = true;
        for (std::size_t k = 0; k < same.size() && together; ++k) {
            const std::optional<std::string> v = theirs->value(same[k]);
            together = v && trimmed(*v) == trimmed(*wanted[k]);
        }
        if (together) out.push_back(entry.path());
    }
    if (std::none_of(out.begin(), out.end(), [&](const fs::path& p) { return p == file; })) out.push_back(file);
    std::sort(out.begin(), out.end(), [](const fs::path& a, const fs::path& b) { return a.filename() < b.filename(); });
    return out;
}

// --- [defaults] ---------------------------------------------------------------

namespace {

bool layerGlob(const std::string& pattern, const std::string& name) {
    const QRegularExpression re(
        QRegularExpression::wildcardToRegularExpression(QString::fromStdString(pattern),
                                                        QRegularExpression::NonPathWildcardConversion),
        QRegularExpression::CaseInsensitiveOption);
    return re.match(QString::fromStdString(name)).hasMatch();
}

const std::array<std::pair<const char*, Orientation>, 4> kSteps{{
    {"flip_h", Orientation::FlipHorizontal},
    {"flip_v", Orientation::FlipVertical},
    {"left", Orientation::RotateLeft},
    {"right", Orientation::RotateRight},
}};

} // namespace

std::optional<Affine2D> orientationFromSteps(const std::vector<std::string>& steps) {
    Affine2D m;
    for (const std::string& step : steps) {
        const auto it = std::find_if(kSteps.begin(), kSteps.end(), [&](const auto& s) { return step == s.first; });
        if (it == kSteps.end()) return std::nullopt;
        m = orientationStep(it->second) * m;   // each step after the ones before
    }
    return m;
}

std::vector<std::string> orientationSteps(const Affine2D& linear) {
    // Every orientation is at most two steps; try the shortest first.
    if (linear == Affine2D{}) return {};
    for (const auto& a : kSteps)
        if (*orientationFromSteps({a.first}) == linear) return {a.first};
    for (const auto& a : kSteps)
        for (const auto& b : kSteps)
            if (*orientationFromSteps({a.first, b.first}) == linear) return {a.first, b.first};
    return {};
}

std::optional<ProfileDefaults> ProfileDefaults::of(const Profile& profile) {
    if (!profile.data().contains(qs("defaults"))) return std::nullopt;
    const std::string where = profile.id() + ": defaults";
    if (!profile.data().value(qs("defaults")).isObject()) fail(where, "must be a table");
    const QJsonObject d = profile.part(qs("defaults"));
    for (auto it = d.begin(); it != d.end(); ++it)
        if (it.key() != qs("trims") && it.key() != qs("turns") && it.key() != qs("hidden"))
            fail(where, "unknown setting \"" + it.key().toStdString() + "\" (trims, turns, hidden)");
    ProfileDefaults out;
    if (d.contains(qs("trims"))) {
        if (!d.value(qs("trims")).isArray()) fail(where, "trims must be a list such as [{ only = \"DATASEC\" }]");
        for (const QJsonValue& v : d.value(qs("trims")).toArray()) {
            const QJsonObject step = v.toObject();
            const bool only = step.contains(qs("only")), without = step.contains(qs("without"));
            if (!v.isObject() || step.size() != 1 || (!only && !without))
                fail(where, "each trim is { only = \"REGION\" } or { without = \"REGION\" }");
            const QJsonValue region = step.value(only ? qs("only") : qs("without"));
            if (!region.isString() || region.toString().trimmed().isEmpty())
                fail(where, "a trim needs a region name");
            out.trims.push_back({only ? TrimMode::ShowOnly : TrimMode::Remove, region.toString().trimmed().toStdString()});
        }
    }
    if (d.contains(qs("turns"))) {
        if (!d.value(qs("turns")).isObject()) fail(where, "turns must be a table of layer = steps");
        const QJsonObject turns = d.value(qs("turns")).toObject();
        for (auto it = turns.begin(); it != turns.end(); ++it) {
            std::vector<std::string> steps;
            if (it.value().isString()) {
                steps.push_back(it.value().toString().toStdString());
            } else if (it.value().isArray()) {
                for (const QJsonValue& step : it.value().toArray()) steps.push_back(step.toString().toStdString());
            }
            const std::optional<Affine2D> m = orientationFromSteps(steps);
            if (steps.empty() || !m)
                fail(where, "turns." + it.key().toStdString() +
                                " must be a step or a list of steps: \"flip_h\", \"flip_v\", \"left\", \"right\"");
            out.turns.emplace_back(it.key().toStdString(), *m);
        }
    }
    if (d.contains(qs("hidden"))) {
        if (!d.value(qs("hidden")).isArray()) fail(where, "hidden must be a list of layer names");
        for (const QJsonValue& v : d.value(qs("hidden")).toArray()) {
            if (!v.isString() || v.toString().trimmed().isEmpty()) fail(where, "hidden must be a list of layer names");
            out.hidden.push_back(v.toString().trimmed().toStdString());
        }
    }
    return out;
}

ViewRecord ProfileDefaults::record(const std::vector<std::string>& layerNames) const {
    ViewRecord r;
    if (!trims.empty()) r.settings.trims = trims;
    std::map<std::string, Affine2D> turned;
    for (const std::string& name : layerNames) {
        const std::pair<std::string, Affine2D>* best = nullptr;
        for (const auto& rule : turns)
            if (layerGlob(rule.first, name) && (!best || rule.first.size() > best->first.size())) best = &rule;
        if (best && !(best->second == Affine2D{})) turned[name] = best->second;
    }
    if (!turned.empty()) r.settings.turns = std::move(turned);
    if (!hidden.empty()) {
        std::map<std::string, bool> visible;
        for (const std::string& name : layerNames)
            visible[name] = std::none_of(hidden.begin(), hidden.end(),
                                         [&](const std::string& h) { return layerGlob(h, name); });
        r.visible = std::move(visible);
    }
    return r;
}

QJsonObject ProfileDefaults::toJson(const ViewRecord& record) {
    QJsonObject d;
    if (record.settings.trims && !record.settings.trims->empty()) {
        QJsonArray trims;
        for (const Trim& t : *record.settings.trims)
            trims.append(QJsonObject{{t.mode == TrimMode::ShowOnly ? qs("only") : qs("without"),
                                      QString::fromStdString(t.region)}});
        d.insert(qs("trims"), trims);
    }
    if (record.settings.turns) {
        QJsonObject turns;
        for (const auto& [layer, m] : *record.settings.turns) {
            const std::vector<std::string> steps = orientationSteps(m);
            if (steps.empty()) continue;
            if (steps.size() == 1) {
                turns.insert(QString::fromStdString(layer), QString::fromStdString(steps.front()));
            } else {
                QJsonArray list;
                for (const std::string& step : steps) list.append(QString::fromStdString(step));
                turns.insert(QString::fromStdString(layer), list);
            }
        }
        if (!turns.isEmpty()) d.insert(qs("turns"), turns);
    }
    if (record.visible) {
        QJsonArray hidden;
        for (const auto& [layer, shown] : *record.visible)
            if (!shown) hidden.append(QString::fromStdString(layer));
        if (!hidden.isEmpty()) d.insert(qs("hidden"), hidden);
    }
    return d;
}

} // namespace fv
