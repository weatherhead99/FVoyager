#include "fv/core/Config.h"

#include <toml++/toml.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <system_error>

namespace fv::config {

namespace fs = std::filesystem;

namespace {

#ifdef _WIN32
constexpr char kListSeparator = ';';
#else
constexpr char kListSeparator = ':';
#endif

std::optional<fs::path> envPath(const char* name) {
#ifdef _WIN32
    std::wstring wide(name, name + std::char_traits<char>::length(name));
    if (const wchar_t* v = _wgetenv(wide.c_str()); v && *v) return fs::path(v);
#else
    if (const char* v = std::getenv(name); v && *v) return fs::path(v);
#endif
    return std::nullopt;
}

std::string lower(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return out;
}

std::string_view typeName(Type t) {
    switch (t) {
    case Type::Bool: return "true or false";
    case Type::Int: return "a whole number";
    case Type::Double: return "a number";
    case Type::String: return "text";
    case Type::StringList: return "a list of text";
    }
    return "";
}

std::vector<std::string> splitPath(std::string_view key) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (true) {
        const std::size_t dot = key.find('.', start);
        parts.emplace_back(key.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start));
        if (dot == std::string_view::npos) break;
        start = dot + 1;
    }
    return parts;
}

/// A TOML basic string: double quotes, with backslash escapes.
std::string quoted(const std::string& s) {
    std::string out = "\"";
    for (const char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", c);
                out += buf;
            } else {
                out += c;
            }
        }
    }
    return out + "\"";
}

/// A TOML node as `key`'s type; nullopt if it is not one.
std::optional<Value> fromNode(const Key& key, const toml::node& node) {
    switch (key.type) {
    case Type::Bool:
        if (auto v = node.value_exact<bool>()) return Value(*v);
        break;
    case Type::Int:
        if (auto v = node.value_exact<std::int64_t>()) return Value(*v);
        break;
    case Type::Double:
        if (auto v = node.value<double>()) return Value(*v);
        break;
    case Type::String:
        if (auto v = node.value_exact<std::string>()) return Value(*v);
        break;
    case Type::StringList:
        if (auto v = node.value_exact<std::string>()) return Value(std::vector<std::string>{*v});
        if (const toml::array* a = node.as_array()) {
            std::vector<std::string> list;
            for (const toml::node& item : *a) {
                auto s = item.value_exact<std::string>();
                if (!s) return std::nullopt;
                list.push_back(*s);
            }
            return Value(std::move(list));
        }
        break;
    }
    return std::nullopt;
}

} // namespace

std::string_view sourceName(Source s) {
    switch (s) {
    case Source::Default: return "default";
    case Source::System: return "system file";
    case Source::User: return "user file";
    case Source::File: return "--config file";
    case Source::Environment: return "environment";
    case Source::CommandLine: return "command line";
    }
    return "";
}

// --- Schema and Locations ----------------------------------------------------

const Key* Schema::find(std::string_view name) const {
    for (const Key& k : keys)
        if (k.name == name) return &k;
    return nullptr;
}

std::string Schema::envName(const Key& key) const {
    std::string out = envPrefix;
    for (const char c : key.name) out += c == '.' ? '_' : char(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

std::string Schema::configEnvName() const { return envPrefix + "CONFIG"; }

Locations Locations::platform() {
    Locations l;
#if defined(_WIN32)
    if (auto p = envPath("PROGRAMDATA")) l.system.push_back(*p / "FVoyager");
    if (auto p = envPath("APPDATA")) l.user = *p / "FVoyager";
#elif defined(__APPLE__)
    l.system.push_back("/Library/Application Support/FVoyager");
    if (auto p = envPath("HOME")) l.user = *p / "Library" / "Application Support" / "FVoyager";
#else
    // /etc/fvoyager first, then $XDG_CONFIG_DIRS (most important first in
    // the variable, so read in reverse).
    l.system.push_back("/etc/fvoyager");
    std::vector<fs::path> xdg;
    if (const char* dirs = std::getenv("XDG_CONFIG_DIRS"); dirs && *dirs) {
        std::string_view all(dirs);
        std::size_t start = 0;
        while (start <= all.size()) {
            const std::size_t end = std::min(all.find(':', start), all.size());
            if (end > start) xdg.emplace_back(fs::path(std::string(all.substr(start, end - start))) / "fvoyager");
            start = end + 1;
        }
    } else {
        xdg.emplace_back("/etc/xdg/fvoyager");
    }
    l.system.insert(l.system.end(), xdg.rbegin(), xdg.rend());
    if (auto p = envPath("XDG_CONFIG_HOME")) l.user = *p / "fvoyager";
    else if (auto h = envPath("HOME")) l.user = *h / ".config" / "fvoyager";
#endif
    return l;
}

// --- Config ------------------------------------------------------------------

Config::Config(Schema schema) : schema_(std::move(schema)) {
    for (const Key& k : schema_.keys) entries_[k.name] = Entry{k.defaultValue, Origin{}, k.defaultValue};
}

void Config::load(const Locations& locations, const fs::path& extraFile) {
    for (const fs::path& dir : locations.system) readFile(dir / schema_.fileName, Source::System, false);
    for (auto& [name, e] : entries_) e.belowUser = e.value;
    if (!locations.user.empty()) {
        userFile_ = locations.user / schema_.fileName;
        readFile(userFile_, Source::User, false);
    }
    fs::path extra = extraFile;
    if (extra.empty())
        if (auto p = envPath(schema_.configEnvName().c_str())) extra = *p;
    if (!extra.empty()) readFile(extra, Source::File, true);
    readEnvironment();
}

void Config::readFile(const fs::path& file, Source source, bool mustExist) {
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) {
        if (mustExist) problems_.push_back({Origin{source, file, {}}, "no such file"});
        return;
    }
    toml::table table;
    try {
        table = toml::parse_file(file.string());
    } catch (const toml::parse_error& e) {
        std::ostringstream msg;
        msg << e.description() << " (line " << e.source().begin.line << ")";
        problems_.push_back({Origin{source, file, {}}, msg.str()});
        return;
    }
    filesRead_.push_back(file);
    // Every leaf, by its dotted path.
    auto walk = [&](auto&& self, const toml::table& t, const std::string& prefix) -> void {
        for (const auto& [k, node] : t) {
            const std::string path = prefix.empty() ? std::string(k.str()) : prefix + "." + std::string(k.str());
            const Key* key = schema_.find(path);
            if (!key && node.is_table()) {
                self(self, *node.as_table(), path);
                continue;
            }
            const Origin origin{source, file, path};
            if (!key) {
                problems_.push_back({origin, "unknown key " + path});
                continue;
            }
            std::optional<Value> v = fromNode(*key, node);
            if (!v) {
                problems_.push_back({origin, path + " must be " + std::string(typeName(key->type))});
                continue;
            }
            if (auto bad = checkValue(*key, *v)) {
                problems_.push_back({origin, *bad});
                continue;
            }
            Entry& e = entries_.find(path)->second;
            e.value = std::move(*v);
            e.origin = origin;
        }
    };
    walk(walk, table, "");
}

void Config::readEnvironment() {
    for (const Key& key : schema_.keys) {
        const std::string name = schema_.envName(key);
        const char* text = std::getenv(name.c_str());
        if (!text) continue;
        std::string error;
        std::optional<Value> v = parseText(key, text, error);
        const Origin origin{Source::Environment, {}, name};
        if (!v) {
            problems_.push_back({origin, name + ": " + error});
            continue;
        }
        Entry& e = entries_.find(key.name)->second;
        e.value = std::move(*v);
        e.origin = origin;
    }
}

bool Config::setFromCommandLine(std::string_view keyName, std::string_view text, std::string_view option) {
    const Origin origin{Source::CommandLine, {}, std::string(option)};
    const Key* key = schema_.find(keyName);
    if (!key) {
        problems_.push_back({origin, "unknown key " + std::string(keyName)});
        return false;
    }
    std::string error;
    std::optional<Value> v = parseText(*key, text, error);
    if (!v) {
        problems_.push_back({origin, std::string(option) + ": " + error});
        return false;
    }
    Entry& e = entries_.find(key->name)->second;
    e.value = std::move(*v);
    e.origin = origin;
    return true;
}

void Config::setValue(std::string_view keyName, Value value, Source source, std::string_view detail) {
    auto it = entries_.find(keyName);
    if (it == entries_.end()) throw std::invalid_argument("fv::config: unknown key " + std::string(keyName));
    it->second.value = std::move(value);
    it->second.origin = Origin{source, {}, std::string(detail)};
}

std::optional<Value> Config::parseText(const Key& key, std::string_view text, std::string& error) const {
    std::optional<Value> v;
    switch (key.type) {
    case Type::Bool: {
        const std::string t = lower(text);
        if (t == "1" || t == "true" || t == "yes" || t == "on") v = Value(true);
        else if (t == "0" || t == "false" || t == "no" || t == "off") v = Value(false);
        break;
    }
    case Type::Int: {
        const std::string t(text);
        std::size_t used = 0;
        try {
            const long long n = std::stoll(t, &used);
            if (used == t.size()) v = Value(std::int64_t(n));
        } catch (const std::exception&) {
        }
        break;
    }
    case Type::Double: {
        const std::string t(text);
        std::size_t used = 0;
        try {
            const double d = std::stod(t, &used);
            if (used == t.size()) v = Value(d);
        } catch (const std::exception&) {
        }
        break;
    }
    case Type::String:
        v = Value(std::string(text));
        break;
    case Type::StringList: {
        if (!text.empty() && text.front() == '[') {   // a TOML array
            try {
                const toml::table t = toml::parse("v = " + std::string(text));
                v = fromNode(key, *t.get("v"));
            } catch (const toml::parse_error&) {
            }
            break;
        }
        std::vector<std::string> list;
        std::size_t start = 0;
        while (start <= text.size()) {
            const std::size_t end = std::min(text.find(kListSeparator, start), text.size());
            if (end > start) list.emplace_back(text.substr(start, end - start));
            start = end + 1;
        }
        v = Value(std::move(list));
        break;
    }
    }
    if (!v) {
        error = key.name + " must be " + std::string(typeName(key.type)) + ", not \"" + std::string(text) + "\"";
        return std::nullopt;
    }
    if (auto bad = checkValue(key, *v)) {
        error = *bad;
        return std::nullopt;
    }
    return v;
}

std::optional<std::string> Config::checkValue(const Key& key, const Value& v) const {
    if (key.type == Type::String && !key.choices.empty()) {
        const std::string& s = std::get<std::string>(v);
        if (std::find(key.choices.begin(), key.choices.end(), s) == key.choices.end()) {
            std::string all;
            for (const std::string& c : key.choices) all += (all.empty() ? "" : ", ") + c;
            return key.name + " must be one of " + all + ", not \"" + s + "\"";
        }
    }
    if (key.type == Type::Int || key.type == Type::Double) {
        const double n = key.type == Type::Int ? static_cast<double>(std::get<std::int64_t>(v)) : std::get<double>(v);
        const auto text = [](double x) {
            char b[32];
            std::snprintf(b, sizeof b, "%.15g", x);
            return std::string(b);
        };
        if (!std::isfinite(n)) return key.name + " must be a finite number, not " + text(n);
        if ((key.min && n < *key.min) || (key.max && n > *key.max)) {
            std::string range = key.min && key.max ? text(*key.min) + " to " + text(*key.max)
                                : key.min        ? "at least " + text(*key.min)
                                                 : "at most " + text(*key.max);
            return key.name + " must be " + range + ", not " + text(n);
        }
    }
    return std::nullopt;
}

const Config::Entry& Config::entry(std::string_view key) const {
    auto it = entries_.find(key);
    if (it == entries_.end()) throw std::invalid_argument("fv::config: unknown key " + std::string(key));
    return it->second;
}

const Value& Config::value(std::string_view key) const { return entry(key).value; }
const Origin& Config::origin(std::string_view key) const { return entry(key).origin; }
bool Config::getBool(std::string_view key) const { return std::get<bool>(value(key)); }
std::int64_t Config::getInt(std::string_view key) const { return std::get<std::int64_t>(value(key)); }
double Config::getDouble(std::string_view key) const { return std::get<double>(value(key)); }
const std::string& Config::getString(std::string_view key) const { return std::get<std::string>(value(key)); }
const std::vector<std::string>& Config::getStrings(std::string_view key) const {
    return std::get<std::vector<std::string>>(value(key));
}

bool Config::overridden(std::string_view key) const {
    const Source s = origin(key).source;
    return s == Source::File || s == Source::Environment || s == Source::CommandLine;
}

std::string Config::toToml(const Value& v) {
    return std::visit(
        [](const auto& x) -> std::string {
            using T = std::decay_t<decltype(x)>;
            if constexpr (std::is_same_v<T, bool>) return x ? "true" : "false";
            else if constexpr (std::is_same_v<T, std::int64_t>) return std::to_string(x);
            else if constexpr (std::is_same_v<T, double>) {
                std::ostringstream out;
                out << toml::value<double>(x);
                return out.str();
            } else if constexpr (std::is_same_v<T, std::string>) return quoted(x);
            else {
                std::string out = "[";
                for (std::size_t i = 0; i < x.size(); ++i) out += (i ? ", " : "") + quoted(x[i]);
                return out + "]";
            }
        },
        v);
}

std::string Config::saveUser(const std::map<std::string, Value>& values) {
    if (userFile_.empty()) return "no folder for the user's settings";
    toml::table table;
    std::error_code ec;
    if (fs::exists(userFile_, ec)) {
        try {
            table = toml::parse_file(userFile_.string());
        } catch (const toml::parse_error& e) {
            return userFile_.string() + " does not parse (" + std::string(e.description()) +
                   "); fix or remove it, then save again";
        }
    }
    for (const auto& [name, v] : values) {
        auto it = entries_.find(name);
        if (it == entries_.end()) return "unknown key " + name;
        const std::vector<std::string> parts = splitPath(name);
        // Walk to the parent table, creating it unless the key is to go.
        const bool remove = v == it->second.belowUser;
        toml::table* t = &table;
        std::vector<std::pair<toml::table*, std::string>> trail;
        for (std::size_t i = 0; t && i + 1 < parts.size(); ++i) {
            toml::node* child = t->get(parts[i]);
            if (!child || !child->is_table()) {
                if (remove) {
                    t = nullptr;
                    break;
                }
                t->insert_or_assign(parts[i], toml::table{});
                child = t->get(parts[i]);
            }
            trail.emplace_back(t, parts[i]);
            t = child->as_table();
        }
        if (remove) {
            if (t) t->erase(parts.back());
            for (auto r = trail.rbegin(); r != trail.rend(); ++r) {   // tables left empty go too
                toml::node* child = r->first->get(r->second);
                if (child && child->is_table() && child->as_table()->empty()) r->first->erase(r->second);
            }
        } else {
            std::visit(
                [&](const auto& x) {
                    using T = std::decay_t<decltype(x)>;
                    if constexpr (std::is_same_v<T, std::vector<std::string>>) {
                        toml::array a;
                        for (const std::string& s : x) a.push_back(s);
                        t->insert_or_assign(parts.back(), std::move(a));
                    } else {
                        t->insert_or_assign(parts.back(), x);
                    }
                },
                v);
        }
    }
    fs::create_directories(userFile_.parent_path(), ec);
    const fs::path temporary = userFile_.string() + ".new";
    {
        std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
        if (!out) return "cannot write " + temporary.string();
        out << "# " << schema_.program << " settings, written by File > Settings (comments are not kept).\n"
            << "# Keys: " << schema_.program << " --help. Values in effect: " << schema_.program
            << " --print-config.\n\n"
            << table << "\n";
        if (!out) return "cannot write " + temporary.string();
    }
    fs::rename(temporary, userFile_, ec);
    if (ec) return "cannot replace " + userFile_.string() + ": " + ec.message();
    for (const auto& [name, v] : values) {
        Entry& e = entries_.find(name)->second;
        if (overridden(name)) continue;
        e.value = v;
        // Back to what the defaults and system files give (reported as the default).
        e.origin = v == e.belowUser ? Origin{} : Origin{Source::User, userFile_, name};
    }
    return {};
}

std::string Config::describe() const {
    std::ostringstream out;
    out << "# " << schema_.program << ": the values in effect, and where each came from.\n";
    for (const Key& key : schema_.keys) {
        const Entry& e = entries_.find(key.name)->second;
        out << key.name << " = " << toToml(e.value) << "   # " << sourceName(e.origin.source);
        if (!e.origin.file.empty()) out << " " << e.origin.file.string();
        else if (!e.origin.detail.empty()) out << " " << e.origin.detail;
        out << "\n";
    }
    return out.str();
}

std::string Config::helpText() const {
    std::ostringstream out;
    out << "Configuration\n"
        << "  Every key below can be set in a TOML file, by an environment variable or\n"
        << "  with --set KEY=VALUE; later wins: defaults, system files, the user file,\n"
        << "  --config FILE (or $" << schema_.configEnvName() << "), the environment, the command line.\n"
        << "  Lists in a variable or --set are separated by '" << kListSeparator << "' (or written [\"a\", \"b\"]).\n"
        << "  Files read, lowest first:\n";
    const Locations l = Locations::platform();
    for (const fs::path& d : l.system) out << "    " << (d / schema_.fileName).string() << "\n";
    if (!l.user.empty()) out << "    " << (l.user / schema_.fileName).string() << "\n";
    out << "\nKeys (TOML key, environment variable, default)\n";
    for (const Key& key : schema_.keys) {
        out << "  " << key.name << "  " << schema_.envName(key) << "  " << toToml(key.defaultValue) << "\n";
        out << "      " << key.help;
        if (!key.choices.empty()) {
            out << " (";
            for (std::size_t i = 0; i < key.choices.size(); ++i) out << (i ? ", " : "") << key.choices[i];
            out << ")";
        }
        out << "\n";
    }
    return out.str();
}

} // namespace fv::config
