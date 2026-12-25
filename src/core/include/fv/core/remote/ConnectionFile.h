#pragma once
// Viewer discovery for the remote API (docs/DESIGN.md §8, "Viewers,
// discovery and remote hosts"): each running viewer publishes
// <runtime dir>/viewer-<name>.json, readable only by the user, and removes
// it on exit. Clients (python/fvoyager) read these files to connect.

#include "fv/core/export.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fv::remote {

/// Bumped for incompatible protocol changes (Hello.protocol_version).
inline constexpr unsigned kProtocolVersion = 1;

/// Default viewer name; further viewers are "fvoyager-2", "fvoyager-3", ...
inline constexpr std::string_view kDefaultViewerName = "fvoyager";

struct ConnectionInfo {
    std::string name;
    unsigned protocolVersion = kProtocolVersion;
    std::string transport = "tcp";
    std::string host = "127.0.0.1";
    int commandPort = 0;
    int dataPort = 0;
    int eventPort = 0;
    std::string key;            ///< auth key sent with every request
    std::int64_t pid = 0;
    std::string server;         ///< e.g. "FVoyager 0.1.0"
    bool window = true;         ///< it shows images; false for a headless server
    double started = 0.0;       ///< seconds since the Unix epoch
};

/// $FVOYAGER_RUNTIME_DIR if set; else $XDG_RUNTIME_DIR/fvoyager (Linux),
/// %LOCALAPPDATA%\FVoyager\runtime (Windows), or a per-user data directory.
FV_CORE_EXPORT std::filesystem::path defaultRuntimeDirectory();

FV_CORE_EXPORT std::string connectionToJson(const ConnectionInfo& info);
/// nullopt if the text is not a valid connection file.
FV_CORE_EXPORT std::optional<ConnectionInfo> connectionFromJson(std::string_view json);

/// Letters, digits, '.', '_' and '-', at most 64 characters.
FV_CORE_EXPORT bool validViewerName(std::string_view name);
FV_CORE_EXPORT std::filesystem::path connectionFilePath(const std::filesystem::path& dir, std::string_view name);

FV_CORE_EXPORT std::int64_t currentProcessId();
FV_CORE_EXPORT bool processAlive(std::int64_t pid);
/// 256 random bits as hex.
FV_CORE_EXPORT std::string generateKey();
FV_CORE_EXPORT double secondsSinceEpoch();

/// Connection files of running viewers, most recently started first.
/// Files of dead processes and unreadable files are removed if `removeStale`.
FV_CORE_EXPORT std::vector<ConnectionInfo> listViewers(const std::filesystem::path& dir, bool removeStale = true);

/// A published connection file, removed again on destruction.
class FV_CORE_EXPORT ConnectionFile {
public:
    /// Claims a name and writes the file atomically (never a partial file).
    /// With an empty info.name the first free default name is used; a given
    /// name already used by a running viewer throws std::runtime_error.
    /// pid, started and (if empty) key are filled in.
    static ConnectionFile publish(const std::filesystem::path& dir, ConnectionInfo info);

    ConnectionFile() = default;
    ConnectionFile(ConnectionFile&& other) noexcept;
    ConnectionFile& operator=(ConnectionFile&& other) noexcept;
    ConnectionFile(const ConnectionFile&) = delete;
    ConnectionFile& operator=(const ConnectionFile&) = delete;
    ~ConnectionFile();

    const ConnectionInfo& info() const { return info_; }
    const std::filesystem::path& path() const { return path_; }
    /// Removes the file now.
    void remove();

private:
    ConnectionInfo info_;
    std::filesystem::path path_;
};

} // namespace fv::remote
