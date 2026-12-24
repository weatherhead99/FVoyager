#include "fv/core/ViewMemory.h"

#include "fv/core/Display.h"
#include "fv/core/Frame.h"
#include "fv/core/Trim.h"
#include "fv/core/World.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QSaveFile>
#include <QStandardPaths>
#include <QString>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <system_error>
#include <utility>
#include <vector>

namespace fv {

namespace fs = std::filesystem;

namespace {

constexpr int kVersion = 1;
const QString kFormat = QStringLiteral("fvoyager-view-memory");

QString toQString(const fs::path& p) {
#ifdef _WIN32
    return QString::fromStdWString(p.wstring());
#else
    return QFile::decodeName(QByteArray::fromStdString(p.string()));
#endif
}

fs::path toPath(const QString& s) {
#ifdef _WIN32
    return fs::path(s.toStdWString());
#else
    return fs::path(QFile::encodeName(s).toStdString());
#endif
}

QString q(const std::string& s) { return QString::fromStdString(s); }

bool number(const QJsonValue& v, double& out) {
    if (!v.isDouble()) return false;
    out = v.toDouble();
    return std::isfinite(out);
}

/// `n` finite numbers, or nothing.
std::optional<std::vector<double>> numbers(const QJsonValue& v, qsizetype n) {
    const QJsonArray a = v.toArray();
    if (!v.isArray() || a.size() != n) return std::nullopt;
    std::vector<double> out(static_cast<std::size_t>(n));
    for (qsizetype i = 0; i < n; ++i)
        if (!number(a[i], out[static_cast<std::size_t>(i)])) return std::nullopt;
    return out;
}

QJsonArray array(std::initializer_list<double> values) {
    QJsonArray a;
    for (double v : values) a.append(v);
    return a;
}

// --- parts ------------------------------------------------------------------------

QJsonObject toJson(const LinearWorld& w) {
    QJsonObject o;
    o[QStringLiteral("scaleX")] = w.scaleX;
    o[QStringLiteral("offsetX")] = w.offsetX;
    o[QStringLiteral("scaleY")] = w.scaleY;
    o[QStringLiteral("offsetY")] = w.offsetY;
    o[QStringLiteral("unit")] = q(w.unit);
    o[QStringLiteral("nameX")] = q(w.nameX);
    o[QStringLiteral("nameY")] = q(w.nameY);
    return o;
}

std::optional<LinearWorld> linearWorldFromJson(const QJsonValue& v) {
    if (!v.isObject()) return std::nullopt;
    const QJsonObject o = v.toObject();
    LinearWorld w;
    if (!number(o[QStringLiteral("scaleX")], w.scaleX) || !number(o[QStringLiteral("offsetX")], w.offsetX) ||
        !number(o[QStringLiteral("scaleY")], w.scaleY) || !number(o[QStringLiteral("offsetY")], w.offsetY))
        return std::nullopt;
    w.unit = o[QStringLiteral("unit")].toString().toStdString();
    if (o[QStringLiteral("nameX")].isString()) w.nameX = o[QStringLiteral("nameX")].toString().toStdString();
    if (o[QStringLiteral("nameY")].isString()) w.nameY = o[QStringLiteral("nameY")].toString().toStdString();
    if (!w.valid()) return std::nullopt;
    return w;
}

QJsonValue toJson(const ColorMap& colors) {
    if (!colors.name().empty() && ColorMap::isPresetName(colors.name()) && ColorMap::preset(colors.name()) == colors)
        return q(colors.name());
    QJsonArray stops;
    for (const ColorStop& s : colors.stops()) stops.append(array({s.position, double(s.color.r), double(s.color.g),
                                                               double(s.color.b), double(s.color.a)}));
    QJsonObject o;
    if (!colors.name().empty()) o[QStringLiteral("name")] = q(colors.name());
    o[QStringLiteral("stops")] = stops;
    return o;
}

std::optional<ColorMap> colorMapFromJson(const QJsonValue& v) {
    if (v.isString()) {
        const std::string name = v.toString().toStdString();
        if (!ColorMap::isPresetName(name)) return std::nullopt;
        return ColorMap::preset(name);
    }
    if (!v.isObject()) return std::nullopt;
    const QJsonObject o = v.toObject();
    std::vector<ColorStop> stops;
    for (const QJsonValue& s : o[QStringLiteral("stops")].toArray()) {
        const auto n = numbers(s, 5);
        if (!n) return std::nullopt;
        const auto channel = [](double c) { return static_cast<std::uint8_t>(std::clamp(std::lround(c), 0L, 255L)); };
        stops.push_back({std::clamp((*n)[0], 0.0, 1.0), Rgba{channel((*n)[1]), channel((*n)[2]), channel((*n)[3]),
                                                              channel((*n)[4])}});
    }
    if (stops.empty()) return std::nullopt;
    return ColorMap(std::move(stops), o[QStringLiteral("name")].toString().toStdString());
}

const char* trimModeText(TrimMode mode) { return mode == TrimMode::ShowOnly ? "only" : "without"; }

std::int64_t nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

/// The store's file names: 40 hex digits (SHA-1 of the path) + ".json".
bool isMemoryFile(const QString& name) {
    if (name.size() != 45 || !name.endsWith(QLatin1String(".json"))) return false;
    for (qsizetype i = 0; i < 40; ++i)
        if (!name[i].isDigit() && !(name[i] >= QLatin1Char('a') && name[i] <= QLatin1Char('f'))) return false;
    return true;
}

QStringList memoryFiles(const fs::path& directory) {
    QStringList out;
    const QDir dir(toQString(directory));
    for (const QString& name : dir.entryList({QStringLiteral("*.json")}, QDir::Files))
        if (isMemoryFile(name)) out << dir.filePath(name);
    return out;
}

std::optional<QJsonObject> readObject(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return std::nullopt;
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) return std::nullopt;
    QJsonObject o = doc.object();
    if (o[QStringLiteral("format")].toString() != kFormat) return std::nullopt;
    return o;
}

} // namespace

// --- JSON -------------------------------------------------------------------------

QJsonObject toJson(const remote::FrameSettings& settings) {
    QJsonObject o;
    if (settings.trims) {
        QJsonArray trims;
        for (const Trim& t : *settings.trims) {
            QJsonObject step;
            step[QStringLiteral("mode")] = QString::fromLatin1(trimModeText(t.mode));
            step[QStringLiteral("region")] = q(t.region);
            trims.append(step);
        }
        o[QStringLiteral("trims")] = trims;
    }
    if (settings.turns) {
        QJsonObject turns;
        for (const auto& [layer, m] : *settings.turns) turns[q(layer)] = array({m.a, m.b, m.c, m.d, m.tx, m.ty});
        o[QStringLiteral("turns")] = turns;
    }
    if (settings.world) {
        const WorldSettings& w = *settings.world;
        QJsonObject world;
        if (w.manual) world[QStringLiteral("manual")] = toJson(*w.manual);
        world[QStringLiteral("useHeader")] = w.useHeader;
        if (w.headerAlt != ' ') world[QStringLiteral("alt")] = QString(QLatin1Char(w.headerAlt));
        o[QStringLiteral("world")] = world;   // a profile's map comes from its profile, not from here
    }
    return o;
}

remote::FrameSettings frameSettingsFromJson(const QJsonObject& o) {
    remote::FrameSettings s;
    if (o[QStringLiteral("trims")].isArray()) {
        std::vector<Trim> trims;
        for (const QJsonValue& v : o[QStringLiteral("trims")].toArray()) {
            const QJsonObject step = v.toObject();
            const QString mode = step[QStringLiteral("mode")].toString();
            const QString region = step[QStringLiteral("region")].toString();
            if (region.isEmpty() || (mode != QLatin1String("only") && mode != QLatin1String("without"))) continue;
            trims.push_back({mode == QLatin1String("only") ? TrimMode::ShowOnly : TrimMode::Remove, region.toStdString()});
        }
        s.trims = std::move(trims);
    }
    if (o[QStringLiteral("turns")].isObject()) {
        std::map<std::string, Affine2D> turns;
        const QJsonObject t = o[QStringLiteral("turns")].toObject();
        for (auto it = t.begin(); it != t.end(); ++it) {
            const auto n = numbers(it.value(), 6);
            if (!n) continue;
            const Affine2D m{(*n)[0], (*n)[1], (*n)[2], (*n)[3], (*n)[4], (*n)[5]};
            if (isOrientation(m) && !(m == Affine2D{})) turns.emplace(it.key().toStdString(), m);
        }
        s.turns = std::move(turns);
    }
    if (o[QStringLiteral("world")].isObject()) {
        const QJsonObject w = o[QStringLiteral("world")].toObject();
        WorldSettings world;
        world.manual = linearWorldFromJson(w[QStringLiteral("manual")]);
        world.useHeader = w[QStringLiteral("useHeader")].toBool(true);
        const QString alt = w[QStringLiteral("alt")].toString();
        if (alt.size() == 1 && alt[0] >= QLatin1Char('A') && alt[0] <= QLatin1Char('Z'))
            world.headerAlt = alt[0].toLatin1();
        s.world = world;
    }
    return s;
}

QJsonObject toJson(const ViewRecord& r) {
    QJsonObject o;
    if (r.view) o[QStringLiteral("view")] = array({r.view->xMin, r.view->xMax, r.view->yMin, r.view->yMax});
    if (r.plane) o[QStringLiteral("plane")] = static_cast<qint64>(*r.plane);
    if (r.levels) o[QStringLiteral("levels")] = array({r.levels->low, r.levels->high});
    if (r.perLayerLevels) o[QStringLiteral("perLayerLevels")] = *r.perLayerLevels;
    if (r.stretch) o[QStringLiteral("stretch")] = q(std::string(stretchName(*r.stretch)));
    if (r.colorMap) o[QStringLiteral("colorMap")] = toJson(*r.colorMap);
    if (r.contrastBias) o[QStringLiteral("contrastBias")] = array({r.contrastBias->contrast, r.contrastBias->bias});
    if (r.visible) {
        QJsonObject visible;
        for (const auto& [layer, shown] : *r.visible) visible[q(layer)] = shown;
        o[QStringLiteral("visible")] = visible;
    }
    if (const QJsonObject settings = toJson(r.settings); !settings.isEmpty()) o[QStringLiteral("settings")] = settings;
    return o;
}

ViewRecord viewRecordFromJson(const QJsonObject& o) {
    ViewRecord r;
    if (const auto v = numbers(o[QStringLiteral("view")], 4); v && (*v)[0] < (*v)[1] && (*v)[2] < (*v)[3])
        r.view = ViewRect{(*v)[0], (*v)[1], (*v)[2], (*v)[3]};
    if (double plane = 0; number(o[QStringLiteral("plane")], plane) && plane >= 0 && plane == std::floor(plane))
        r.plane = static_cast<std::size_t>(plane);
    if (const auto l = numbers(o[QStringLiteral("levels")], 2)) r.levels = Levels{(*l)[0], (*l)[1]};
    if (o[QStringLiteral("perLayerLevels")].isBool()) r.perLayerLevels = o[QStringLiteral("perLayerLevels")].toBool();
    if (o[QStringLiteral("stretch")].isString())
        r.stretch = stretchFromName(o[QStringLiteral("stretch")].toString().toStdString());
    r.colorMap = colorMapFromJson(o[QStringLiteral("colorMap")]);
    if (const auto cb = numbers(o[QStringLiteral("contrastBias")], 2); cb && (*cb)[0] > 0.0)
        r.contrastBias = ContrastBias{(*cb)[0], (*cb)[1]};
    if (o[QStringLiteral("visible")].isObject()) {
        std::map<std::string, bool> visible;
        const QJsonObject v = o[QStringLiteral("visible")].toObject();
        for (auto it = v.begin(); it != v.end(); ++it)
            if (it.value().isBool()) visible.emplace(it.key().toStdString(), it.value().toBool());
        r.visible = std::move(visible);
    }
    r.settings = frameSettingsFromJson(o[QStringLiteral("settings")].toObject());
    return r;
}

// --- the store ----------------------------------------------------------------------

FileStamp FileStamp::of(const fs::path& file) {
    const QFileInfo info(toQString(file));
    if (!info.exists() || !info.isFile()) return {};
    return {info.size(), info.lastModified().toMSecsSinceEpoch()};
}

ViewMemory::ViewMemory(fs::path directory) : ViewMemory(std::move(directory), Limits{}) {}

ViewMemory::ViewMemory(fs::path directory, Limits limits) : directory_(std::move(directory)), limits_(limits) {}

fs::path ViewMemory::defaultDirectory() {
    return toPath(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)) / "views";
}

fs::path ViewMemory::canonical(const fs::path& file) {
    std::error_code ec;
    const fs::path absolute = fs::absolute(file, ec);
    if (ec) return file.lexically_normal();
    fs::path c = fs::weakly_canonical(absolute, ec);
    return ec ? absolute.lexically_normal() : c;
}

fs::path ViewMemory::fileFor(const fs::path& canonicalPath) const {
    const QByteArray hash =
        QCryptographicHash::hash(toQString(canonicalPath).toUtf8(), QCryptographicHash::Sha1).toHex();
    return directory_ / (hash.toStdString() + ".json");
}

std::optional<ViewMemory::Loaded> ViewMemory::load(const fs::path& file) const {
    const fs::path path = canonical(file);
    const std::optional<QJsonObject> o = readObject(toQString(fileFor(path)));
    if (!o || (*o)[QStringLiteral("path")].toString() != toQString(path)) return std::nullopt;   // none, or another file's

    Loaded out;
    FileMemory& m = out.memory;
    m.path = path;
    m.stamp.size = (*o)[QStringLiteral("size")].toInteger(-1);
    m.stamp.modified = (*o)[QStringLiteral("modified")].toInteger(0);
    m.lastShown = (*o)[QStringLiteral("lastShown")].toInteger(0);
    const QJsonObject entries = (*o)[QStringLiteral("entries")].toObject();
    for (auto it = entries.begin(); it != entries.end(); ++it)
        if (it.value().isObject()) m.entries.emplace(it.key().toStdString(), viewRecordFromJson(it.value().toObject()));
    const QJsonObject plugins = (*o)[QStringLiteral("plugins")].toObject();
    for (auto it = plugins.begin(); it != plugins.end(); ++it)
        if (it.value().isObject()) m.plugins.emplace(it.key().toStdString(), it.value().toObject());
    if ((*o)[QStringLiteral("profile")].isString()) m.profile = (*o)[QStringLiteral("profile")].toString().toStdString();
    m.untrimmed = (*o)[QStringLiteral("untrimmed")].toBool(false);

    out.changed = !(m.stamp == FileStamp::of(path));
    if (out.changed)
        for (auto& [key, record] : m.entries) {   // they may not fit the file as it is now
            record.view.reset();
            record.plane.reset();
            record.levels.reset();
            record.perLayerLevels.reset();
        }
    return out;
}

bool ViewMemory::save(FileMemory memory) {
    memory.path = canonical(memory.path);
    if (memory.entries.empty() && memory.plugins.empty() && !memory.profile && !memory.untrimmed) {
        forget(memory.path);
        return true;
    }
    memory.stamp = FileStamp::of(memory.path);
    memory.lastShown = nowMs();

    QJsonObject o;
    o[QStringLiteral("format")] = kFormat;
    o[QStringLiteral("version")] = kVersion;
    o[QStringLiteral("path")] = toQString(memory.path);
    o[QStringLiteral("size")] = static_cast<qint64>(memory.stamp.size);
    o[QStringLiteral("modified")] = static_cast<qint64>(memory.stamp.modified);
    o[QStringLiteral("lastShown")] = static_cast<qint64>(memory.lastShown);
    QJsonObject entries;
    for (const auto& [key, record] : memory.entries) entries[q(key)] = toJson(record);
    o[QStringLiteral("entries")] = entries;
    QJsonObject plugins;
    for (const auto& [id, values] : memory.plugins) plugins[q(id)] = values;
    o[QStringLiteral("plugins")] = plugins;
    if (memory.profile) o[QStringLiteral("profile")] = q(*memory.profile);
    if (memory.untrimmed) o[QStringLiteral("untrimmed")] = true;

    if (!QDir().mkpath(toQString(directory_))) return false;
    QSaveFile f(toQString(fileFor(memory.path)));   // written whole or not at all
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(QJsonDocument(o).toJson(QJsonDocument::Indented));
    return f.commit();
}

void ViewMemory::forget(const fs::path& file) { QFile::remove(toQString(fileFor(canonical(file)))); }

void ViewMemory::forgetAll() {
    for (const QString& path : memoryFiles(directory_)) QFile::remove(path);
}

std::size_t ViewMemory::size() const { return static_cast<std::size_t>(memoryFiles(directory_).size()); }

std::size_t ViewMemory::prune() {
    std::size_t dropped = 0;
    const std::int64_t oldest =
        nowMs() - std::chrono::duration_cast<std::chrono::milliseconds>(limits_.maxAge).count();
    std::vector<std::pair<std::int64_t, QString>> kept;   // last shown, file
    for (const QString& path : memoryFiles(directory_)) {
        const std::optional<QJsonObject> o = readObject(path);
        const std::int64_t lastShown = o ? (*o)[QStringLiteral("lastShown")].toInteger(0) : 0;
        if (!o || lastShown < oldest) {
            dropped += QFile::remove(path) ? 1 : 0;
            continue;
        }
        kept.emplace_back(lastShown, path);
    }
    if (kept.size() > limits_.maxFiles) {
        std::sort(kept.begin(), kept.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        for (std::size_t i = limits_.maxFiles; i < kept.size(); ++i) dropped += QFile::remove(kept[i].second) ? 1 : 0;
    }
    return dropped;
}

} // namespace fv
