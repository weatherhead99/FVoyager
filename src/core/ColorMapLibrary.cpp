#include "fv/core/ColorMapLibrary.h"

#include "fv/core/ColorMapFile.h"

#include <QFile>
#include <QStandardPaths>
#include <QString>

#include <algorithm>
#include <cctype>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace fv {

namespace {

namespace fs = std::filesystem;

constexpr std::string_view kReversed = "_r";

/// Every format readColorMap() reads by extension; other files are left alone.
bool isColorMapFile(const fs::path& file) {
    static const std::vector<std::string> kExtensions{".json", ".sao", ".lut", ".cpt", ".txt", ".csv", ".tsv", ".dat"};
    std::string ext = file.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return std::find(kExtensions.begin(), kExtensions.end(), ext) != kExtensions.end();
}

bool endsWithReversed(std::string_view name) {
    return name.size() > kReversed.size() && name.substr(name.size() - kReversed.size()) == kReversed;
}

fs::path toPath(const QString& s) {
#ifdef _WIN32
    return fs::path(s.toStdWString());
#else
    return fs::path(QFile::encodeName(s).toStdString());
#endif
}

/// A file name for a map's name: characters that are not safe in file
/// names on every system become '_'.
std::string fileStem(const std::string& name) {
    std::string out = name;
    for (char& ch : out) {
        const auto c = static_cast<unsigned char>(ch);
        if (!(std::isalnum(c) || c == ' ' || c == '-' || c == '_' || c == '.' || c >= 128)) ch = '_';
    }
    if (!out.empty() && out.front() == '.') out.front() = '_';
    return out;
}

struct Shared {
    std::mutex mutex;
    std::shared_ptr<const ColorMapLibrary> library = std::make_shared<ColorMapLibrary>();
};

Shared& sharedState() {
    static Shared state;
    return state;
}

} // namespace

ColorMapLibrary::ColorMapLibrary(fs::path directory) : directory_(std::move(directory)) {
    std::error_code ec;
    if (!fs::is_directory(directory_, ec)) return;
    std::vector<fs::path> files;
    for (fs::directory_iterator it(directory_, ec), end; !ec && it != end; it.increment(ec))
        if (isColorMapFile(it->path()) && it->is_regular_file(ec)) files.push_back(it->path());
    if (ec) problems_.push_back(Problem{directory_, "could not list the folder: " + ec.message()});
    std::sort(files.begin(), files.end());
    for (const fs::path& file : files) {
        ColorMap map;
        try {
            map = readColorMap(file);
        } catch (const std::exception& e) {
            problems_.push_back(Problem{file, e.what()});
            continue;
        }
        std::string name = map.name();
        if (!isValidOwnName(name) || entry(name)) name = file.stem().string();
        if (!isValidOwnName(name) || entry(name)) {
            problems_.push_back(Problem{file, "its name, '" + map.name() + "', and its file name are taken (by a preset or another map) or end in \"_r\""});
            continue;
        }
        add(Entry{name, ColorMap(map.stops(), name), file});
    }
}

fs::path ColorMapLibrary::defaultDirectory() {
    return toPath(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)) / "FVoyager" / "FVoyager" /
           "colormaps";
}

bool ColorMapLibrary::isValidOwnName(std::string_view name) {
    return !name.empty() && !ColorMap::isPresetName(name) && !endsWithReversed(name);
}

const ColorMapLibrary::Entry* ColorMapLibrary::entry(std::string_view name) const {
    const auto it = std::lower_bound(own_.begin(), own_.end(), name,
                                     [](const Entry& e, std::string_view n) { return e.name < n; });
    return it != own_.end() && it->name == name ? &*it : nullptr;
}

void ColorMapLibrary::add(Entry e) {
    own_.erase(std::remove_if(own_.begin(), own_.end(), [&](const Entry& o) { return o.name == e.name; }), own_.end());
    const auto at = std::lower_bound(own_.begin(), own_.end(), e.name,
                                     [](const Entry& o, const std::string& n) { return o.name < n; });
    own_.insert(at, std::move(e));
}

std::vector<std::string> ColorMapLibrary::ownNames() const {
    std::vector<std::string> out;
    for (const Entry& e : own_) out.push_back(e.name);
    return out;
}

std::vector<std::string> ColorMapLibrary::names() const {
    std::vector<std::string> out = ColorMap::presetNames();
    for (const Entry& e : own_) out.push_back(e.name);
    return out;
}

bool ColorMapLibrary::isOwn(std::string_view name) const { return entry(name) != nullptr; }

std::optional<ColorMap> ColorMapLibrary::find(std::string_view name) const {
    if (ColorMap::isPresetName(name)) return ColorMap::preset(name);
    if (const Entry* e = entry(name)) return e->map;
    if (endsWithReversed(name))
        if (const Entry* e = entry(name.substr(0, name.size() - kReversed.size()))) return e->map.reversed();
    return std::nullopt;
}

std::optional<fs::path> ColorMapLibrary::fileOf(std::string_view name) const {
    if (const Entry* e = entry(name)) return e->file;
    return std::nullopt;
}

fs::path ColorMapLibrary::save(const ColorMap& map, const std::string& name) {
    if (name.empty()) throw std::invalid_argument("a colour map needs a name");
    if (ColorMap::isPresetName(name)) throw std::invalid_argument("'" + name + "' is a built-in colour map's name");
    if (endsWithReversed(name))
        throw std::invalid_argument("'" + name + "' ends in \"_r\", which names a reversed map");
    if (directory_.empty()) throw std::logic_error("this colour map library has no folder");

    std::error_code ec;
    fs::create_directories(directory_, ec);
    if (ec) throw std::runtime_error("could not make " + directory_.string() + ": " + ec.message());
    fs::path file;
    if (const Entry* e = entry(name)) {
        file = e->file;
    } else {
        const std::string stem = fileStem(name);
        file = directory_ / (stem + ".json");
        for (int n = 2; fs::exists(file, ec); ++n) file = directory_ / (stem + "-" + std::to_string(n) + ".json");
    }
    const ColorMap named(map.stops(), name);
    writeColorMap(named, file);
    add(Entry{name, named, file});
    return file;
}

std::shared_ptr<const ColorMapLibrary> ColorMapLibrary::shared() {
    Shared& s = sharedState();
    const std::lock_guard lock(s.mutex);
    return s.library;
}

void ColorMapLibrary::setShared(std::shared_ptr<const ColorMapLibrary> library) {
    if (!library) library = std::make_shared<ColorMapLibrary>();
    Shared& s = sharedState();
    const std::lock_guard lock(s.mutex);
    s.library = std::move(library);
}

std::optional<ColorMap> namedColorMap(std::string_view name) { return ColorMapLibrary::shared()->find(name); }

} // namespace fv
