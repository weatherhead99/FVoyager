#include "fv/core/remote/ConnectionFile.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <locale>
#include <map>
#include <random>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <variant>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fv::remote {

namespace fs = std::filesystem;

namespace {

// --- minimal JSON for flat objects of strings, numbers and booleans ---------

std::string jsonString(std::string_view s) {
    std::string out = "\"";
    for (char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        switch (ch) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", c);
                out += buf;
            } else {
                out += ch;
            }
        }
    }
    return out + "\"";
}

using JsonValue = std::variant<std::string, double, bool>;

class FlatJsonParser {
public:
    explicit FlatJsonParser(std::string_view text) : s_(text) {}

    std::optional<std::map<std::string, JsonValue>> parse() {
        std::map<std::string, JsonValue> out;
        skipSpace();
        if (!eat('{')) return std::nullopt;
        skipSpace();
        if (eat('}')) return finish(out);
        for (;;) {
            skipSpace();
            auto key = parseString();
            if (!key) return std::nullopt;
            skipSpace();
            if (!eat(':')) return std::nullopt;
            skipSpace();
            auto value = parseValue();
            if (!value) return std::nullopt;
            out[*key] = std::move(*value);
            skipSpace();
            if (eat(',')) continue;
            if (eat('}')) return finish(out);
            return std::nullopt;
        }
    }

private:
    std::optional<std::map<std::string, JsonValue>> finish(std::map<std::string, JsonValue>& out) {
        skipSpace();
        if (i_ != s_.size()) return std::nullopt;
        return std::move(out);
    }
    void skipSpace() {
        while (i_ < s_.size() && (s_[i_] == ' ' || s_[i_] == '\n' || s_[i_] == '\r' || s_[i_] == '\t')) ++i_;
    }
    bool eat(char c) {
        if (i_ < s_.size() && s_[i_] == c) {
            ++i_;
            return true;
        }
        return false;
    }
    bool eatWord(std::string_view w) {
        if (s_.substr(i_, w.size()) != w) return false;
        i_ += w.size();
        return true;
    }
    std::optional<std::string> parseString() {
        if (!eat('"')) return std::nullopt;
        std::string out;
        while (i_ < s_.size()) {
            char c = s_[i_++];
            if (c == '"') return out;
            if (c != '\\') {
                out += c;
                continue;
            }
            if (i_ >= s_.size()) return std::nullopt;
            c = s_[i_++];
            switch (c) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                if (i_ + 4 > s_.size()) return std::nullopt;
                unsigned code = 0;
                for (int k = 0; k < 4; ++k) {
                    const char h = s_[i_++];
                    code <<= 4;
                    if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
                    else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(h - 'A' + 10);
                    else return std::nullopt;
                }
                // Connection files are ASCII; encode the BMP code point as UTF-8.
                if (code < 0x80) {
                    out += static_cast<char>(code);
                } else if (code < 0x800) {
                    out += static_cast<char>(0xC0 | (code >> 6));
                    out += static_cast<char>(0x80 | (code & 0x3F));
                } else {
                    out += static_cast<char>(0xE0 | (code >> 12));
                    out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
                    out += static_cast<char>(0x80 | (code & 0x3F));
                }
                break;
            }
            default: return std::nullopt;
            }
        }
        return std::nullopt;
    }
    std::optional<JsonValue> parseValue() {
        if (i_ >= s_.size()) return std::nullopt;
        if (s_[i_] == '"') {
            auto str = parseString();
            if (!str) return std::nullopt;
            return JsonValue{std::move(*str)};
        }
        if (eatWord("true")) return JsonValue{true};
        if (eatWord("false")) return JsonValue{false};
        if (eatWord("null")) return JsonValue{std::string{}};
        const std::size_t start = i_;
        while (i_ < s_.size() && (std::isdigit(static_cast<unsigned char>(s_[i_])) || s_[i_] == '-' ||
                                  s_[i_] == '+' || s_[i_] == '.' || s_[i_] == 'e' || s_[i_] == 'E'))
            ++i_;
        if (start == i_) return std::nullopt;
        std::istringstream in{std::string(s_.substr(start, i_ - start))};
        in.imbue(std::locale::classic());
        double v = 0.0;
        if (!(in >> v) || in.peek() != std::char_traits<char>::eof()) return std::nullopt;
        return JsonValue{v};
    }

    std::string_view s_;
    std::size_t i_ = 0;
};

std::optional<std::string> readFile(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::nullopt;
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

bool isConnectionFileName(const fs::path& p) {
    const std::string name = p.filename().string();
    return name.size() > 12 && name.rfind("viewer-", 0) == 0 && p.extension() == ".json";
}

void ensurePrivateDirectory(const fs::path& dir) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) throw std::runtime_error("cannot create runtime directory " + dir.string() + ": " + ec.message());
#ifndef _WIN32
    fs::permissions(dir, fs::perms::owner_all, fs::perm_options::replace, ec);
#endif
}

// Writes `text` to a new file readable only by the user.
void writePrivateFile(const fs::path& path, const std::string& text) {
#ifdef _WIN32
    // %LOCALAPPDATA% is already private to the user.
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
    if (!out) throw std::runtime_error("cannot write " + path.string());
#else
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) throw std::runtime_error("cannot write " + path.string() + ": " + std::strerror(errno));
    std::size_t done = 0;
    while (done < text.size()) {
        const ssize_t n = ::write(fd, text.data() + done, text.size() - done);
        if (n < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            throw std::runtime_error("cannot write " + path.string() + ": " + std::strerror(errno));
        }
        done += static_cast<std::size_t>(n);
    }
    ::close(fd);
#endif
}

// Atomically creates `to` from `from`; false if `to` already exists.
bool linkNew(const fs::path& from, const fs::path& to) {
#ifdef _WIN32
    return MoveFileExW(from.c_str(), to.c_str(), 0) != 0;   // no REPLACE_EXISTING
#else
    if (::link(from.c_str(), to.c_str()) == 0) return true;
    if (errno == EEXIST) return false;
    throw std::runtime_error("cannot create " + to.string() + ": " + std::strerror(errno));
#endif
}

// True if `path` exists and belongs to a running viewer; removes it otherwise.
bool claimedByLiveViewer(const fs::path& path) {
    auto text = readFile(path);
    if (!text) return fs::exists(path);
    auto info = connectionFromJson(*text);
    if (info && processAlive(info->pid)) return true;
    std::error_code ec;
    fs::remove(path, ec);
    return false;
}

} // namespace

fs::path defaultRuntimeDirectory() {
    if (const char* dir = std::getenv("FVOYAGER_RUNTIME_DIR"); dir && *dir) return fs::path(dir);
#ifdef _WIN32
    if (const char* local = std::getenv("LOCALAPPDATA"); local && *local)
        return fs::path(local) / "FVoyager" / "runtime";
    return fs::temp_directory_path() / "FVoyager" / "runtime";
#else
    if (const char* xdg = std::getenv("XDG_RUNTIME_DIR"); xdg && *xdg) return fs::path(xdg) / "fvoyager";
    const char* home = std::getenv("HOME");
    const fs::path base = (home && *home) ? fs::path(home) : fs::temp_directory_path();
#ifdef __APPLE__
    return base / "Library" / "Application Support" / "FVoyager" / "runtime";
#else
    return base / ".local" / "share" / "fvoyager" / "runtime";
#endif
#endif
}

std::string connectionToJson(const ConnectionInfo& info) {
    std::ostringstream o;
    o.imbue(std::locale::classic());
    o.precision(17);
    o << "{\n"
      << "  \"name\": " << jsonString(info.name) << ",\n"
      << "  \"protocol_version\": " << info.protocolVersion << ",\n"
      << "  \"transport\": " << jsonString(info.transport) << ",\n"
      << "  \"host\": " << jsonString(info.host) << ",\n"
      << "  \"command_port\": " << info.commandPort << ",\n"
      << "  \"data_port\": " << info.dataPort << ",\n"
      << "  \"event_port\": " << info.eventPort << ",\n"
      << "  \"key\": " << jsonString(info.key) << ",\n"
      << "  \"pid\": " << info.pid << ",\n"
      << "  \"server\": " << jsonString(info.server) << ",\n"
      << "  \"window\": " << (info.window ? "true" : "false") << ",\n"
      << "  \"started\": " << info.started << "\n"
      << "}\n";
    return o.str();
}

std::optional<ConnectionInfo> connectionFromJson(std::string_view json) {
    auto obj = FlatJsonParser(json).parse();
    if (!obj) return std::nullopt;
    auto str = [&](const char* key) -> std::optional<std::string> {
        auto it = obj->find(key);
        if (it == obj->end() || !std::holds_alternative<std::string>(it->second)) return std::nullopt;
        return std::get<std::string>(it->second);
    };
    auto num = [&](const char* key) -> std::optional<double> {
        auto it = obj->find(key);
        if (it == obj->end() || !std::holds_alternative<double>(it->second)) return std::nullopt;
        return std::get<double>(it->second);
    };
    auto port = [&](const char* key) -> std::optional<int> {
        auto v = num(key);
        if (!v || *v < 1 || *v > 65535 || *v != static_cast<int>(*v)) return std::nullopt;
        return static_cast<int>(*v);
    };

    ConnectionInfo info;
    auto name = str("name");
    auto key = str("key");
    auto pid = num("pid");
    auto version = num("protocol_version");
    auto cmd = port("command_port"), data = port("data_port"), events = port("event_port");
    if (!name || !key || !pid || !version || !cmd || !data || !events) return std::nullopt;
    info.name = *name;
    info.key = *key;
    info.pid = static_cast<std::int64_t>(*pid);
    info.protocolVersion = static_cast<unsigned>(*version);
    info.commandPort = *cmd;
    info.dataPort = *data;
    info.eventPort = *events;
    if (auto v = str("transport")) info.transport = *v;
    if (auto v = str("host")) info.host = *v;
    if (auto v = str("server")) info.server = *v;
    if (auto it = obj->find("window"); it != obj->end() && std::holds_alternative<bool>(it->second))
        info.window = std::get<bool>(it->second);
    if (auto v = num("started")) info.started = *v;
    return info;
}

bool validViewerName(std::string_view name) {
    if (name.empty() || name.size() > 64) return false;
    for (char c : name)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '.' || c == '_' || c == '-')) return false;
    return name != "." && name != "..";
}

fs::path connectionFilePath(const fs::path& dir, std::string_view name) {
    return dir / ("viewer-" + std::string(name) + ".json");
}

std::int64_t currentProcessId() {
#ifdef _WIN32
    return static_cast<std::int64_t>(GetCurrentProcessId());
#else
    return static_cast<std::int64_t>(::getpid());
#endif
}

bool processAlive(std::int64_t pid) {
    if (pid <= 0) return false;
#ifdef _WIN32
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (!h) return GetLastError() == ERROR_ACCESS_DENIED;
    DWORD code = 0;
    const bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
    CloseHandle(h);
    return alive;
#else
    if (::kill(static_cast<pid_t>(pid), 0) == 0) return true;
    return errno == EPERM;
#endif
}

std::string generateKey() {
    std::random_device rd;
    static constexpr char hex[] = "0123456789abcdef";
    std::string key;
    key.reserve(64);
    for (int i = 0; i < 8; ++i) {
        std::uint32_t v = rd();
        for (int k = 0; k < 8; ++k) {
            key += hex[v & 0xF];
            v >>= 4;
        }
    }
    return key;
}

double secondsSinceEpoch() {
    using namespace std::chrono;
    return duration<double>(system_clock::now().time_since_epoch()).count();
}

std::vector<ConnectionInfo> listViewers(const fs::path& dir, bool removeStale) {
    std::vector<ConnectionInfo> out;
    std::error_code ec;
    fs::directory_iterator it(dir, ec);
    if (ec) return out;
    for (const fs::directory_entry& entry : it) {
        if (!isConnectionFileName(entry.path())) continue;
        auto text = readFile(entry.path());
        std::optional<ConnectionInfo> info = text ? connectionFromJson(*text) : std::nullopt;
        if (info && processAlive(info->pid)) {
            out.push_back(std::move(*info));
        } else if (removeStale) {
            std::error_code rmEc;
            fs::remove(entry.path(), rmEc);
        }
    }
    std::sort(out.begin(), out.end(),
              [](const ConnectionInfo& a, const ConnectionInfo& b) { return a.started > b.started; });
    return out;
}

ConnectionFile ConnectionFile::publish(const fs::path& dir, ConnectionInfo info) {
    if (!info.name.empty() && !validViewerName(info.name))
        throw std::runtime_error("invalid viewer name '" + info.name + "'");
    ensurePrivateDirectory(dir);
    info.pid = currentProcessId();
    info.started = secondsSinceEpoch();
    if (info.key.empty()) info.key = generateKey();

    const bool fixedName = !info.name.empty();
    const fs::path tmp = dir / (".viewer-" + std::to_string(info.pid) + "-" + generateKey().substr(0, 8) + ".tmp");
    struct TmpGuard {
        fs::path p;
        ~TmpGuard() {
            std::error_code ec;
            fs::remove(p, ec);
        }
    } guard{tmp};

    for (int n = 1; n <= 1000; ++n) {
        if (!fixedName) info.name = n == 1 ? std::string(kDefaultViewerName)
                                           : std::string(kDefaultViewerName) + "-" + std::to_string(n);
        const fs::path target = connectionFilePath(dir, info.name);
        // Two tries per name: the second after removing a stale file.
        for (int attempt = 0; attempt < 2; ++attempt) {
            writePrivateFile(tmp, connectionToJson(info));
            if (linkNew(tmp, target)) {
                ConnectionFile file;
                file.info_ = std::move(info);
                file.path_ = target;
                return file;
            }
            if (claimedByLiveViewer(target)) break;
        }
        if (fixedName) throw std::runtime_error("a viewer named '" + info.name + "' is already running");
    }
    throw std::runtime_error("no free viewer name in " + dir.string());
}

ConnectionFile::ConnectionFile(ConnectionFile&& other) noexcept
    : info_(std::move(other.info_)), path_(std::exchange(other.path_, {})) {}

ConnectionFile& ConnectionFile::operator=(ConnectionFile&& other) noexcept {
    if (this != &other) {
        remove();
        info_ = std::move(other.info_);
        path_ = std::exchange(other.path_, {});
    }
    return *this;
}

ConnectionFile::~ConnectionFile() { remove(); }

void ConnectionFile::remove() {
    if (path_.empty()) return;
    std::error_code ec;
    fs::remove(path_, ec);
    path_.clear();
}

} // namespace fv::remote
