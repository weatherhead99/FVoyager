#pragma once
// Memory of what was shown, between runs (docs/DESIGN.md §5, "Settings and
// memory between runs"): one JSON file per data file, with a ViewRecord per
// entry the window showed and plugins' own per-file values. Qt Core only,
// so it is tested headless.

#include "fv/core/ViewRecord.h"
#include "fv/core/export.h"
#include "fv/core/remote/RemoteApi.h"

#include <QJsonObject>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>

namespace fv {

// --- JSON -------------------------------------------------------------------------
// Unset parts are left out; reading skips parts that are missing or malformed,
// so a file from another version loses at most those parts.

FV_CORE_EXPORT QJsonObject toJson(const remote::FrameSettings& settings);
FV_CORE_EXPORT remote::FrameSettings frameSettingsFromJson(const QJsonObject& json);
FV_CORE_EXPORT QJsonObject toJson(const ViewRecord& record);
FV_CORE_EXPORT ViewRecord viewRecordFromJson(const QJsonObject& json);

// --- the store ----------------------------------------------------------------------

/// A data file as it was when last shown; another size or time means the
/// file changed.
struct FileStamp {
    std::int64_t size = -1;
    std::int64_t modified = 0;   ///< ms since the epoch
    friend bool operator==(const FileStamp&, const FileStamp&) = default;
    /// Of the file now; size -1 if it cannot be read.
    FV_CORE_EXPORT static FileStamp of(const std::filesystem::path& file);
};

/// What is remembered of one data file.
struct FileMemory {
    std::filesystem::path path;                   ///< canonical (set by ViewMemory)
    FileStamp stamp;                              ///< set by ViewMemory::save
    std::int64_t lastShown = 0;                   ///< ms since the epoch; set by save
    std::map<std::string, ViewRecord> entries;    ///< by the window's record key: "hdu:<n>", "mosaic"
    /// Plugins' values (PluginMemory) by plugin id: {"file": {...},
    /// "entries": {"<entry key>": {...}}}, kept as they wrote them.
    std::map<std::string, QJsonObject> plugins;
    /// The instrument profile chosen by hand for the file: its id, or ""
    /// for none; unset: the best match (docs/DESIGN.md §3).
    std::optional<std::string> profile;
    /// The profile shows each output whole, spread apart, instead of
    /// trimmed to its image area (Image ▸ Profile ▸ Trim to Image Area).
    bool untrimmed = false;
};

class FV_CORE_EXPORT ViewMemory {
public:
    struct Limits {
        std::size_t maxFiles = 1000;
        std::chrono::hours maxAge{24 * 365};
    };

    /// Keeps its files in `directory` (made when first saving). Two
    /// constructors, not `Limits limits = {}`: GCC cannot use a nested
    /// struct's member initializers in a default argument of its class.
    explicit ViewMemory(std::filesystem::path directory);
    ViewMemory(std::filesystem::path directory, Limits limits);

    /// The application's data directory + "views" (QStandardPaths; set the
    /// application's and organisation's names first).
    static std::filesystem::path defaultDirectory();

    const std::filesystem::path& directory() const { return directory_; }

    struct Loaded {
        FileMemory memory;
        /// The file changed since (another size or time): the entries' view,
        /// plane and levels were dropped, as they may not fit; trims, turns,
        /// world settings, stretch, colour map, layers shown and the
        /// plugins' values are kept.
        bool changed = false;
    };
    /// What is remembered of `file` (any path to it); nullopt if nothing.
    std::optional<Loaded> load(const std::filesystem::path& file) const;

    /// Remembers `memory` for its `path` (any path to the file), stamped with
    /// the file's size and time and now as last shown; replaces what was
    /// there. Nothing in it (no entries, no plugin values): forgets the file.
    /// False if it could not be written.
    bool save(FileMemory memory);

    void forget(const std::filesystem::path& file);
    /// Forgets every file.
    void forgetAll();
    /// Drops files last shown longer ago than maxAge, then the oldest beyond
    /// maxFiles, and unreadable entries. Files that cannot be found are kept
    /// (a disk not mounted now); maxAge drops them in time. Returns how many
    /// were dropped.
    std::size_t prune();
    /// How many files are remembered.
    std::size_t size() const;

    /// The canonical form of `file` that memory is keyed by.
    static std::filesystem::path canonical(const std::filesystem::path& file);

private:
    std::filesystem::path fileFor(const std::filesystem::path& canonicalPath) const;

    std::filesystem::path directory_;
    Limits limits_;
};

} // namespace fv
