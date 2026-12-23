#include "fv/core/Profile.h"

#include "fv/core/Metadata.h"

#include <QFile>
#include <QJsonArray>
#include <QRegularExpression>
#include <QStandardPaths>

#include <toml++/toml.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>

namespace fv {

namespace fs = std::filesystem;

namespace {

fs::path toPath(const QString& s) {
#ifdef _WIN32
    return fs::path(s.toStdWString());
#else
    return fs::path(QFile::encodeName(s).toStdString());
#endif
}

QString qstr(std::string_view s) { return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size())); }

std::string label(const std::string& source) { return source.empty() ? std::string("profile") : source; }

/// "source:line:column: what", for a problem found at `node`.
[[noreturn]] void fail(const std::string& source, const toml::node& node, const std::string& what) {
    std::ostringstream out;
    out << label(source) << ':' << node.source().begin.line << ':' << node.source().begin.column << ": " << what;
    throw std::runtime_error(out.str());
}

[[noreturn]] void fail(const std::string& source, const std::string& what) {
    throw std::runtime_error(label(source) + ": " + what);
}

toml::table parseToml(std::string_view text, const std::string& source) {
    try {
        return toml::parse(text, source);
    } catch (const toml::parse_error& e) {
        std::ostringstream out;
        out << label(source) << ':' << e.source().begin.line << ':' << e.source().begin.column << ": "
            << e.description();
        throw std::runtime_error(out.str());
    }
}

std::string readText(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) throw std::runtime_error(file.string() + ": cannot be read");
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

QJsonValue toJson(const toml::node& node);

QJsonObject toJson(const toml::table& table) {
    QJsonObject object;
    for (auto&& [key, value] : table) object.insert(qstr(key.str()), toJson(value));
    return object;
}

QJsonValue toJson(const toml::node& node) {
    switch (node.type()) {
    case toml::node_type::table:
        return toJson(*node.as_table());
    case toml::node_type::array: {
        QJsonArray array;
        for (const toml::node& item : *node.as_array()) array.append(toJson(item));
        return array;
    }
    case toml::node_type::string:
        return qstr(node.as_string()->get());
    case toml::node_type::integer:
        return QJsonValue(static_cast<qint64>(node.as_integer()->get()));
    case toml::node_type::floating_point:
        return node.as_floating_point()->get();
    case toml::node_type::boolean:
        return node.as_boolean()->get();
    default: {   // dates and times
        std::ostringstream out;
        node.visit([&out](auto&& value) { out << value; });
        return QString::fromStdString(out.str());
    }
    }
}

/// `*` and `?` wildcards, case-insensitive, over the whole text.
bool globMatch(QStringView pattern, QStringView text) {
    qsizetype p = 0, t = 0, star = -1, mark = 0;
    while (t < text.size()) {
        if (p < pattern.size() && (pattern[p] == u'?' || pattern[p].toCaseFolded() == text[t].toCaseFolded())) {
            ++p;
            ++t;
        } else if (p < pattern.size() && pattern[p] == u'*') {
            star = p++;
            mark = t;
        } else if (star >= 0) {
            p = star + 1;
            t = ++mark;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == u'*') ++p;
    return p == pattern.size();
}

QString trimmed(const std::string& s) { return qstr(s).trimmed(); }

bool validId(std::string_view id) {
    return !id.empty() && std::all_of(id.begin(), id.end(), [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.';
    });
}

/// Two positive whole numbers, e.g. `[4096, 6144]`.
std::array<std::size_t, 2> sizePair(const std::string& source, const toml::node& node, const char* what) {
    const toml::array* array = node.as_array();
    if (!array || array->size() != 2) fail(source, node, std::string(what) + " must be two whole numbers");
    std::array<std::size_t, 2> out{};
    for (std::size_t i = 0; i < 2; ++i) {
        const std::optional<std::int64_t> v = (*array)[i].value<std::int64_t>();
        if (!v || *v < 0 || !(*array)[i].is_integer())
            fail(source, node, std::string(what) + " must be two whole numbers");
        out[i] = static_cast<std::size_t>(*v);
    }
    return out;
}

} // namespace

Profile Profile::parse(std::string_view text, const std::string& source) {
    const toml::table root = parseToml(text, source);
    Profile profile;

    const toml::node* versionNode = root.get("version");
    if (!versionNode) fail(source, "`version = 1` is missing");
    if (!versionNode->is_integer() || versionNode->as_integer()->get() != kVersion)
        fail(source, *versionNode, "version must be " + std::to_string(kVersion));

    if (const toml::node* idNode = root.get("id")) {
        if (!idNode->is_string()) fail(source, *idNode, "id must be a string");
        profile.id_ = idNode->as_string()->get();
    } else {
        profile.id_ = fs::path(source).stem().string();
        if (profile.id_.empty()) fail(source, "id is missing");
    }
    if (!validId(profile.id_))
        fail(source, "the id \"" + profile.id_ + "\" may only hold letters, digits, '-', '_' and '.'");
    profile.name_ = profile.id_;
    if (const toml::node* nameNode = root.get("name")) {
        if (!nameNode->is_string()) fail(source, *nameNode, "name must be a string");
        profile.name_ = nameNode->as_string()->get();
    }
    if (const toml::node* descriptionNode = root.get("description")) {
        if (!descriptionNode->is_string()) fail(source, *descriptionNode, "description must be a string");
        profile.description_ = descriptionNode->as_string()->get();
    }

    if (const toml::node* matchNode = root.get("match")) {
        const toml::table* match = matchNode->as_table();
        if (!match) fail(source, *matchNode, "match must be a table");
        for (auto&& [key, value] : *match) {
            const std::string_view what = key.str();
            if (what == "header") {
                const toml::table* header = value.as_table();
                if (!header) fail(source, value, "match.header must be a table of keyword = value");
                for (auto&& [keyword, test] : *header) {
                    Condition c;
                    c.kind = Condition::Kind::Header;
                    c.key = std::string(keyword.str());
                    if (test.is_string()) {
                        c.test = Condition::Test::Glob;
                        c.pattern = qstr(test.as_string()->get());
                    } else if (test.is_integer() || test.is_floating_point()) {
                        c.test = Condition::Test::Number;
                        c.number = test.is_integer() ? static_cast<double>(test.as_integer()->get())
                                                     : test.as_floating_point()->get();
                    } else if (test.is_boolean()) {
                        c.test = Condition::Test::Bool;
                        c.flag = test.as_boolean()->get();
                    } else {
                        fail(source, test, "match.header." + c.key + ": a string (a * and ? glob), number or boolean");
                    }
                    profile.conditions_.push_back(std::move(c));
                }
            } else if (what == "file") {
                if (!value.is_string()) fail(source, value, "match.file must be a file-name pattern");
                Condition c;
                c.kind = Condition::Kind::File;
                c.pattern = qstr(value.as_string()->get());
                profile.conditions_.push_back(std::move(c));
            } else if (what == "hdus") {
                Condition c;
                c.kind = Condition::Kind::Hdus;
                c.test = Condition::Test::Range;
                if (value.is_integer()) {
                    c.number = c.high = static_cast<double>(value.as_integer()->get());
                } else {
                    const std::array<std::size_t, 2> range = sizePair(source, value, "match.hdus");
                    c.number = static_cast<double>(range[0]);
                    c.high = static_cast<double>(range[1]);
                    if (c.high < c.number) fail(source, value, "match.hdus: [lowest, highest]");
                }
                profile.conditions_.push_back(std::move(c));
            } else if (what == "size") {
                Condition c;
                c.kind = Condition::Kind::Size;
                c.size = sizePair(source, value, "match.size");
                profile.conditions_.push_back(std::move(c));
            } else {
                fail(source, value, "unknown match condition \"" + std::string(what) + "\" (header, file, hdus, size)");
            }
        }
    }

    profile.data_ = toJson(root);
    return profile;
}

Profile Profile::read(const fs::path& file) {
    Profile profile = parse(readText(file), file.string());
    profile.file_ = file;
    return profile;
}

namespace {

bool plainValue(const QJsonValue& v) {
    if (v.isObject()) return false;
    if (!v.isArray()) return true;
    const QJsonArray a = v.toArray();
    return std::all_of(a.begin(), a.end(), [](const QJsonValue& item) { return !item.isObject() && !item.isArray(); });
}

toml::table tomlTable(const QJsonObject& o, int depth, bool inArray);

void tomlAppend(toml::array& array, const QJsonValue& v);

template <typename Put>
void tomlValue(const QJsonValue& v, int depth, Put&& put) {
    if (v.isObject()) {
        put(tomlTable(v.toObject(), depth + 1, false));
    } else if (v.isArray()) {
        toml::array a;
        for (const QJsonValue& item : v.toArray()) tomlAppend(a, item);
        put(std::move(a));
    } else if (v.isBool()) {
        put(v.toBool());
    } else if (v.isDouble()) {
        const double d = v.toDouble();
        if (std::isfinite(d) && d == std::floor(d) && std::fabs(d) < 9.0e15) put(static_cast<std::int64_t>(d));
        else put(d);
    } else {
        put(v.toString().toStdString());
    }
}

void tomlAppend(toml::array& array, const QJsonValue& v) {
    if (v.isObject()) {
        array.push_back(tomlTable(v.toObject(), 2, true));
        return;
    }
    tomlValue(v, 1, [&](auto&& value) { array.push_back(std::forward<decltype(value)>(value)); });
}

toml::table tomlTable(const QJsonObject& o, int depth, bool inArray) {
    toml::table t;
    for (auto it = o.begin(); it != o.end(); ++it) {
        const std::string key = it.key().toStdString();
        tomlValue(it.value(), depth,
                  [&](auto&& value) { t.insert_or_assign(key, std::forward<decltype(value)>(value)); });
    }
    // Small tables of plain values below the top level read best on one line.
    if (inArray || (depth >= 2 && std::all_of(o.begin(), o.end(), [](const QJsonValue& v) { return plainValue(v); })))
        t.is_inline(true);
    return t;
}

} // namespace

std::string Profile::toToml(const QJsonObject& data) {
    std::ostringstream out;
    out << tomlTable(data, 0, false) << '\n';
    return out.str();
}

bool Profile::met(const Condition& c, const ProfileMatchInput& input) const {
    switch (c.kind) {
    case Condition::Kind::File:
        return globMatch(c.pattern, qstr(input.fileName));
    case Condition::Kind::Hdus: {
        const auto n = static_cast<double>(input.imageSizes.size());
        return n >= c.number && n <= c.high;
    }
    case Condition::Kind::Size:
        return !input.imageSizes.empty() &&
               std::all_of(input.imageSizes.begin(), input.imageSizes.end(),
                           [&](const std::array<std::size_t, 2>& s) { return s == c.size; });
    case Condition::Kind::Header:
        for (const Metadata* header : input.headers) {
            if (!header) continue;
            const MetadataRecord* record = header->find(c.key);
            if (!record) continue;
            const QString value = trimmed(record->value);
            switch (c.test) {
            case Condition::Test::Glob:
                if (globMatch(c.pattern, value)) return true;
                break;
            case Condition::Test::Number: {
                const std::optional<double> n = header->number(c.key);
                if (n && std::abs(*n - c.number) <= 1e-9 * std::max(1.0, std::abs(c.number))) return true;
                break;
            }
            case Condition::Test::Bool: {
                const QString v = value.toUpper();
                if ((v == u"T" || v == u"TRUE") == c.flag && (v == u"T" || v == u"TRUE" || v == u"F" || v == u"FALSE"))
                    return true;
                break;
            }
            case Condition::Test::Range:
                break;
            }
        }
        return false;
    }
    return false;
}

int Profile::match(const ProfileMatchInput& input) const {
    if (conditions_.empty()) return 0;
    int score = 0;
    for (const Condition& c : conditions_) {
        if (!met(c, input)) return 0;
        switch (c.kind) {
        case Condition::Kind::Header:
        case Condition::Kind::File:
            score += 4;
            break;
        case Condition::Kind::Hdus:
            score += 2;
            break;
        case Condition::Kind::Size:
            score += 1;
            break;
        }
    }
    return score;
}

std::vector<std::string> Profile::detectorTypesUsed() const {
    std::set<std::string> used;
    const QJsonObject detectors = part(QStringLiteral("layout")).value(QStringLiteral("detectors")).toObject();
    for (auto it = detectors.begin(); it != detectors.end(); ++it) {
        const QJsonValue type = it.value().toObject().value(QStringLiteral("type"));
        if (type.isString()) used.insert(type.toString().toStdString());
    }
    return {used.begin(), used.end()};
}

bool Profile::hasDetectorType(std::string_view name) const {
    return part(QStringLiteral("detector_types")).contains(qstr(name));
}

void Profile::addDetectorType(const std::string& name, const QJsonObject& type) {
    QJsonObject types = part(QStringLiteral("detector_types"));
    if (types.contains(qstr(name))) return;
    types.insert(qstr(name), type);
    data_.insert(QStringLiteral("detector_types"), types);
}

ProfileLibrary::ProfileLibrary(const std::vector<fs::path>& folders) {
    std::map<std::string, QJsonObject> types;
    std::map<std::string, Profile> byId;
    const auto tomlFiles = [](const fs::path& folder) {
        std::vector<fs::path> files;
        std::error_code ec;
        if (!fs::is_directory(folder, ec)) return files;
        for (const fs::directory_entry& entry : fs::directory_iterator(folder, ec)) {
            std::string ext = entry.path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
            if (ext == ".toml" && entry.is_regular_file(ec)) files.push_back(entry.path());
        }
        std::sort(files.begin(), files.end());
        return files;
    };

    for (const fs::path& folder : folders) {
        for (const fs::path& file : tomlFiles(folder / "detectors")) {
            try {
                types[file.stem().string()] = toJson(parseToml(readText(file), file.string()));
            } catch (const std::exception& e) {
                problems_.push_back({file, e.what()});
            }
        }
        std::map<std::string, fs::path> here;   // ids from this folder
        for (const fs::path& file : tomlFiles(folder)) {
            try {
                Profile profile = Profile::read(file);
                const auto [it, added] = here.emplace(profile.id(), file);
                if (!added) {
                    problems_.push_back({file, "the same id (\"" + profile.id() + "\") as " +
                                                   it->second.filename().string() + "; left out"});
                    continue;
                }
                byId.insert_or_assign(profile.id(), std::move(profile));
            } catch (const std::exception& e) {
                problems_.push_back({file, e.what()});
            }
        }
    }

    for (auto& [id, profile] : byId) {
        bool complete = true;
        for (const std::string& type : profile.detectorTypesUsed()) {
            if (profile.hasDetectorType(type)) continue;
            if (const auto it = types.find(type); it != types.end()) {
                profile.addDetectorType(type, it->second);
            } else {
                problems_.push_back({profile.file(), "detector type \"" + type +
                                                         "\" is defined neither in the profile nor in detectors/" +
                                                         type + ".toml; left out"});
                complete = false;
            }
        }
        if (complete) profiles_.push_back(std::move(profile));
    }
}

fs::path ProfileLibrary::userDirectory() {
    return toPath(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)) / "FVoyager" / "FVoyager" /
           "profiles";
}

const Profile* ProfileLibrary::find(std::string_view id) const {
    const auto it = std::lower_bound(profiles_.begin(), profiles_.end(), id,
                                     [](const Profile& p, std::string_view i) { return p.id() < i; });
    return it != profiles_.end() && it->id() == id ? &*it : nullptr;
}

std::vector<ProfileLibrary::Match> ProfileLibrary::matches(const ProfileMatchInput& input) const {
    std::vector<Match> out;
    for (const Profile& p : profiles_)
        if (const int score = p.match(input); score > 0) out.push_back({&p, score});
    std::stable_sort(out.begin(), out.end(), [](const Match& a, const Match& b) { return a.score > b.score; });
    return out;   // profiles_ is sorted by id, so ties stay in id order
}

ProfileLibrary::Choice ProfileLibrary::best(const ProfileMatchInput& input) const {
    const std::vector<Match> all = matches(input);
    if (all.empty()) return {};
    return {all.front().profile, all.size() > 1 && all[1].score == all.front().score};
}

} // namespace fv
