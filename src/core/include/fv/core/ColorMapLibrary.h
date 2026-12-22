#pragma once
// The colour maps known by name: the presets, plus one's own maps kept in a
// folder (saved as ParaView JSON; files of any format readColorMap() reads
// may be dropped in). See DESIGN.md, §5 Colour maps.

#include "fv/core/ColorMap.h"
#include "fv/core/export.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fv {

class FV_CORE_EXPORT ColorMapLibrary {
public:
    /// A file of the folder that was not taken in, and why.
    struct Problem {
        std::filesystem::path file;
        std::string message;
    };

    /// The presets only.
    ColorMapLibrary() = default;
    /// The presets plus the maps in `directory` (files of the formats
    /// readColorMap() reads, by extension), read now. A missing folder is
    /// an empty one.
    explicit ColorMapLibrary(std::filesystem::path directory);

    /// `colormaps` in FVoyager's data folder (on Linux
    /// ~/.local/share/FVoyager/FVoyager/colormaps); the same for the viewer
    /// and fvoyager-server, which has no application name.
    static std::filesystem::path defaultDirectory();

    const std::filesystem::path& directory() const { return directory_; }
    /// Files that could not be read, or whose map has no free name.
    const std::vector<Problem>& problems() const { return problems_; }

    /// Own maps' names, sorted. A map is named by its file's `Name`, or, when
    /// that is a preset's, another map's or ends in "_r", by its file name.
    std::vector<std::string> ownNames() const;
    /// The presets, then the own maps.
    std::vector<std::string> names() const;
    bool isOwn(std::string_view name) const;   ///< an own map's name, without "_r"

    /// The map of that name: a preset, or an own map; "<name>_r" reversed.
    std::optional<ColorMap> find(std::string_view name) const;
    bool contains(std::string_view name) const { return find(name).has_value(); }
    /// The file an own map was read from or saved to.
    std::optional<std::filesystem::path> fileOf(std::string_view name) const;

    /// Saves `map` under `name` in the folder (creating it), replacing an own
    /// map of that name, and adds it here. Returns its file. Throws
    /// std::invalid_argument for a name that is empty, a preset's or ends in
    /// "_r", std::logic_error without a folder, and std::runtime_error when
    /// the file cannot be written.
    std::filesystem::path save(const ColorMap& map, const std::string& name);

    /// Whether `name` may name an own map (not empty, not a preset's, no "_r"
    /// at the end).
    static bool isValidOwnName(std::string_view name);

    /// The library the process uses to resolve names (the remote API, the
    /// window). Presets only until setShared(). Safe to call from any thread.
    static std::shared_ptr<const ColorMapLibrary> shared();
    static void setShared(std::shared_ptr<const ColorMapLibrary> library);

private:
    struct Entry {
        std::string name;
        ColorMap map;
        std::filesystem::path file;
    };
    const Entry* entry(std::string_view name) const;
    void add(Entry entry);

    std::filesystem::path directory_;
    std::vector<Entry> own_;   ///< sorted by name
    std::vector<Problem> problems_;
};

/// The shared library's map of that name (a preset or an own map, "_r"
/// reversed), or nothing.
FV_CORE_EXPORT std::optional<ColorMap> namedColorMap(std::string_view name);

} // namespace fv
