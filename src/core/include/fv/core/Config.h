#pragma once

// Layered configuration for fvoyager and fvoyager-server (docs/DESIGN.md
// §10, Configuration). Every key can be set in a TOML file, by an
// environment variable or on the command line; later sources win:
//
//   defaults < system files < the user's file < --config FILE
//            < environment variables < the command line
//
// Keys are dotted TOML paths ("files.memory_mb"). A key's environment
// variable is the program's prefix and the key in capitals with dots as
// underscores (FVOYAGER_FILES_MEMORY_MB, FVOYAGER_SERVER_FILES_MEMORY_MB).

#include "fv/core/export.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace fv::config {

enum class Type { Bool, Int, Double, String, StringList };

using Value = std::variant<bool, std::int64_t, double, std::string, std::vector<std::string>>;

/// One key a program understands.
struct Key {
    std::string name;   ///< dotted TOML path
    Type type = Type::String;
    Value defaultValue;
    std::string help;   ///< one line, for --help and --print-config
    /// Allowed values of a String key (empty: any).
    std::vector<std::string> choices;
    /// The range of an Int or Double key (inclusive).
    std::optional<double> min, max;
};

enum class Source { Default, System, User, File, Environment, CommandLine };

/// Where a key's value came from.
struct Origin {
    Source source = Source::Default;
    std::filesystem::path file;   ///< for System, User and File
    std::string detail;           ///< the variable or option, for Environment and CommandLine
};

/// What a program's configuration is called and where it lives.
struct FV_CORE_EXPORT Schema {
    std::string program;     ///< "fvoyager", for messages
    std::string fileName;    ///< "fvoyager.toml", "server.toml"
    std::string envPrefix;   ///< "FVOYAGER_", "FVOYAGER_SERVER_"
    std::vector<Key> keys;

    const Key* find(std::string_view name) const;
    std::string envName(const Key& key) const;
    /// The variable that names a --config file: FVOYAGER_CONFIG, FVOYAGER_SERVER_CONFIG.
    std::string configEnvName() const;
};

/// The directories searched, lowest priority first.
struct FV_CORE_EXPORT Locations {
    std::vector<std::filesystem::path> system;   ///< e.g. /etc/fvoyager, /etc/xdg/fvoyager
    std::filesystem::path user;                  ///< e.g. ~/.config/fvoyager
    /// The platform's own: XDG on Linux, %PROGRAMDATA% and %APPDATA% on
    /// Windows, /Library and ~/Library/Application Support on macOS.
    static Locations platform();
};

/// A value from the environment or the command line that is not of the
/// key's type, an unknown key in a file, a file that does not parse...
struct Problem {
    Origin origin;
    std::string message;
};

class FV_CORE_EXPORT Config {
public:
    explicit Config(Schema schema);

    /// Reads the files and the environment (as getenv sees it). `extraFile`:
    /// a --config file (else the configEnvName() variable, if set). A file
    /// that is missing is skipped, except `extraFile`.
    void load(const Locations& locations, const std::filesystem::path& extraFile = {});
    /// Sets a key from the command line (an option, or --set key=value).
    /// False, with a problem, if the key is unknown or the text not of its type.
    bool setFromCommandLine(std::string_view key, std::string_view text, std::string_view option);
    /// Sets a key's value as if from the command line; for options whose
    /// value is already typed (a repeated --root, say).
    void setValue(std::string_view key, Value value, Source source, std::string_view detail = {});

    bool getBool(std::string_view key) const;
    std::int64_t getInt(std::string_view key) const;
    double getDouble(std::string_view key) const;
    const std::string& getString(std::string_view key) const;
    const std::vector<std::string>& getStrings(std::string_view key) const;
    const Value& value(std::string_view key) const;
    const Origin& origin(std::string_view key) const;
    /// Set by an environment variable or the command line: the user file
    /// cannot change it for this run.
    bool overridden(std::string_view key) const;

    const Schema& schema() const { return schema_; }
    const std::vector<Problem>& problems() const { return problems_; }
    /// The user file this configuration reads and saveUser() writes.
    const std::filesystem::path& userFile() const { return userFile_; }
    /// The files read, lowest priority first (the ones that exist).
    const std::vector<std::filesystem::path>& filesRead() const { return filesRead_; }

    /// Writes `values` into the user file, keeping its other keys. A value
    /// equal to what the defaults and system files give is removed from the
    /// file instead, so a later system-wide change reaches this user. The
    /// values also become this configuration's, unless overridden. Returns
    /// an error message, empty on success.
    std::string saveUser(const std::map<std::string, Value>& values);

    /// Every key, its value and where it came from, as TOML with comments
    /// (--print-config).
    std::string describe() const;
    /// The keys, their variables and the files, for the end of --help.
    std::string helpText() const;

    /// The text of a value in TOML (`true`, `16`, `"x"`, `["a", "b"]`).
    static std::string toToml(const Value& v);

private:
    struct Entry {
        Value value;
        Origin origin;
        Value belowUser;   ///< the value from the defaults and system files only
    };
    Schema schema_;
    std::map<std::string, Entry, std::less<>> entries_;
    std::vector<Problem> problems_;
    std::filesystem::path userFile_;
    std::vector<std::filesystem::path> filesRead_;

    void readFile(const std::filesystem::path& file, Source source, bool mustExist);
    void readEnvironment();
    const Entry& entry(std::string_view key) const;
    std::optional<Value> parseText(const Key& key, std::string_view text, std::string& error) const;
    std::optional<std::string> checkValue(const Key& key, const Value& v) const;
};

FV_CORE_EXPORT std::string_view sourceName(Source s);

} // namespace fv::config
