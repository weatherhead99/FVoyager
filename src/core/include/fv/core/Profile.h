#pragma once
// Instrument profiles (docs/DESIGN.md §3, "Instrument profiles"): TOML files
// describing one instrument, read into JSON for the rest of the code, and a
// library of them that picks the best match for a file.

#include "fv/core/export.h"

#include <QJsonObject>
#include <QString>

#include <array>
#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace fv {

class Metadata;

/// What matching looks at for one file: read when it opens, so matching
/// costs nothing extra.
struct ProfileMatchInput {
    std::string fileName;                                ///< without its folder
    std::vector<const Metadata*> headers;                ///< primary first, then each image HDU's
    std::vector<std::array<std::size_t, 2>> imageSizes;  ///< width, height of each image HDU
};

class FV_CORE_EXPORT Profile {
public:
    static constexpr int kVersion = 1;

    /// Parses a profile from TOML text. `source` names it in errors and
    /// gives the id when the profile has none (its file's stem). Throws
    /// std::runtime_error ("source:line:column: what") on bad TOML, a
    /// missing or other `version`, or a malformed `match`.
    static Profile parse(std::string_view text, const std::string& source = "");
    /// Reads and parses a file; the id defaults to its stem.
    static Profile read(const std::filesystem::path& file);
    /// TOML text for a profile's JSON (as data() gives it): objects become
    /// tables, small ones of plain values inline (`{ x_mm = 1, ... }`), and
    /// whole numbers integers. parse() of the text gives the same data.
    static std::string toToml(const QJsonObject& data);

    const std::string& id() const { return id_; }
    const std::string& name() const { return name_; }
    const std::string& description() const { return description_; }
    /// The file it was read from; empty when parsed from text.
    const std::filesystem::path& file() const { return file_; }

    /// The whole profile as JSON (TOML tables are objects; integers are
    /// numbers; dates and times are strings).
    const QJsonObject& data() const { return data_; }
    /// One top-level table (e.g. "layout", "plugins"); empty if absent.
    QJsonObject part(const QString& key) const { return data_.value(key).toObject(); }

    /// Whether it has `match` conditions; one without is only ever chosen
    /// by hand.
    bool matchable() const { return !conditions_.empty(); }
    /// 0 if some condition fails (or there are none), else a score: more
    /// and stronger conditions score higher. A header keyword or the file
    /// name counts 4, the number of image HDUs 2, the image size 1.
    int match(const ProfileMatchInput& input) const;

    /// Detector types named by `[layout.detectors]`, each once, sorted.
    std::vector<std::string> detectorTypesUsed() const;
    /// Whether `[detector_types.<name>]` is in the profile.
    bool hasDetectorType(std::string_view name) const;
    /// Adds a shared detector type (ProfileLibrary); one already there wins.
    void addDetectorType(const std::string& name, const QJsonObject& type);

private:
    struct Condition {
        enum class Kind { Header, File, Hdus, Size };
        enum class Test { Glob, Number, Bool, Range };
        Kind kind = Kind::Header;
        Test test = Test::Glob;
        std::string key;      ///< header keyword
        QString pattern;      ///< glob or regular expression
        double number = 0.0;  ///< Number; Range: low
        double high = 0.0;    ///< Range: high
        bool flag = false;    ///< Bool
        std::array<std::size_t, 2> size{};
    };
    bool met(const Condition& condition, const ProfileMatchInput& input) const;

    std::string id_, name_, description_;
    std::filesystem::path file_;
    QJsonObject data_;
    std::vector<Condition> conditions_;
};

/// The profiles in some folders (shipped first, the user's last).
class FV_CORE_EXPORT ProfileLibrary {
public:
    /// A file that was not taken in, and why.
    struct Problem {
        std::filesystem::path file;
        std::string message;
    };
    struct Match {
        const Profile* profile = nullptr;
        int score = 0;
    };
    struct Choice {
        const Profile* profile = nullptr;   ///< null: no profile matches
        bool tie = false;                   ///< another matched with the same score
    };

    ProfileLibrary() = default;
    /// Reads `*.toml` in each folder, in order: a later folder's profile
    /// replaces an earlier one with the same id. Shared detector types are
    /// `detectors/<name>.toml` in each folder (a later one replaces an
    /// earlier one); a profile's own `[detector_types.<name>]` wins over
    /// them. A profile naming a type defined nowhere is left out, with a
    /// problem. Missing folders are empty ones.
    explicit ProfileLibrary(const std::vector<std::filesystem::path>& folders);

    /// `profiles` in FVoyager's data folder (on Linux
    /// ~/.local/share/FVoyager/FVoyager/profiles), next to `colormaps`.
    static std::filesystem::path userDirectory();

    /// Sorted by id.
    const std::vector<Profile>& profiles() const { return profiles_; }
    const Profile* find(std::string_view id) const;
    const std::vector<Problem>& problems() const { return problems_; }

    /// Every profile that matches, best first (then by id).
    std::vector<Match> matches(const ProfileMatchInput& input) const;
    /// The best match, and whether another scored the same.
    Choice best(const ProfileMatchInput& input) const;

private:
    std::vector<Profile> profiles_;
    std::vector<Problem> problems_;
};

} // namespace fv
