#include "ArchonConfig.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <stdexcept>

namespace fv::plugins::archon {

namespace {

std::string_view trim(std::string_view s) {
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    while (!s.empty() && space(s.front())) s.remove_prefix(1);
    while (!s.empty() && space(s.back())) s.remove_suffix(1);
    return s;
}

std::string upper(std::string_view s) {
    std::string out(s);
    for (char& c : out) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

std::string unquote(std::string_view s) {
    s = trim(s);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
    return std::string(s);
}

bool parseInteger(std::string_view text, long long& out) {
    text = trim(text);
    if (!text.empty() && text.front() == '+') text.remove_prefix(1);
    const char* end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, out);
    return ec == std::errc{} && ptr == end && !text.empty();
}

bool parseNumber(std::string_view text, double& out) {
    const std::string s(trim(text));
    if (s.empty()) return false;
    char* end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end == s.c_str() + s.size();
}

[[noreturn]] void bad(const std::string& why) { throw std::invalid_argument(why); }

} // namespace

const std::string* AcfFile::find(std::string_view section, std::string_view key) const {
    const auto s = sections.find(upper(section));
    if (s == sections.end()) return nullptr;
    const auto k = s->second.find(upper(key));
    return k == s->second.end() ? nullptr : &k->second;
}

AcfFile parseAcf(std::string_view text) {
    AcfFile acf;
    std::string section = "CONFIG";
    while (!text.empty()) {
        const std::size_t nl = text.find('\n');
        std::string_view line = trim(text.substr(0, nl));
        text = nl == std::string_view::npos ? std::string_view{} : text.substr(nl + 1);
        if (line.empty() || line.front() == ';' || line.front() == '#') continue;
        if (line.front() == '[') {
            const std::size_t close = line.find(']');
            if (close != std::string_view::npos) section = upper(trim(line.substr(1, close - 1)));
            continue;
        }
        const std::size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string key = upper(trim(line.substr(0, eq)));
        if (!key.empty()) acf.sections[section][key] = unquote(line.substr(eq + 1));
    }
    return acf;
}

Tap parseTapLine(std::string_view text) {
    std::vector<std::string_view> fields;
    for (std::string_view rest = trim(text);;) {
        const std::size_t comma = rest.find(',');
        fields.push_back(trim(rest.substr(0, comma)));
        if (comma == std::string_view::npos) break;
        rest = rest.substr(comma + 1);
    }
    if (fields.size() > 3) bad("tap line \"" + std::string(text) + "\" has more than tap, gain and offset");

    Tap tap;
    tap.name = std::string(fields[0]);
    const std::string name = upper(fields[0]);
    if (name.size() < 4 || name[0] != 'A' || (name[1] != 'D' && name[1] != 'M') ||
        (name.back() != 'L' && name.back() != 'R'))
        bad("tap \"" + tap.name + "\" is not ADnL, ADnR, AMnL or AMnR");
    tap.adm = name[1] == 'M';
    tap.rightToLeft = name.back() == 'R';
    long long channel = 0;
    const int maxChannel = tap.adm ? 72 : 16;
    if (!parseInteger(std::string_view(name).substr(2, name.size() - 3), channel) || channel < 1 || channel > maxChannel)
        bad("tap \"" + tap.name + "\": the channel must be 1 to " + std::to_string(maxChannel));
    tap.channel = static_cast<int>(channel);
    if (fields.size() > 1 && !parseNumber(fields[1], tap.gain)) bad("tap \"" + tap.name + "\": gain is not a number");
    if (fields.size() > 2 && !parseInteger(fields[2], tap.offset))
        bad("tap \"" + tap.name + "\": offset is not an integer");
    return tap;
}

ArchonConfig readConfig(const AcfFile& acf) {
    const auto integer = [&](const char* key, bool required, long long fallback) {
        const std::string* value = acf.find("CONFIG", key);
        if (!value) {
            if (required) bad(std::string("the configuration has no ") + key);
            return fallback;
        }
        long long out = 0;
        if (!parseInteger(*value, out)) bad(std::string(key) + " = \"" + *value + "\" is not an integer");
        return out;
    };

    ArchonConfig config;
    const long long taps = integer("TAPLINES", true, 0);
    if (taps < 1 || taps > 64) bad("TAPLINES must be 1 to 64 (it is " + std::to_string(taps) + ")");
    for (long long i = 0; i < taps; ++i) {
        const std::string key = "TAPLINE" + std::to_string(i);
        const std::string* value = acf.find("CONFIG", key);
        if (!value) bad("the configuration has TAPLINES = " + std::to_string(taps) + " but no " + key);
        try {
            config.taps.push_back(parseTapLine(*value));
        } catch (const std::invalid_argument& e) {
            bad(key + ": " + e.what());
        }
    }
    config.pixelCount = integer("PIXELCOUNT", true, 0);
    config.lineCount = integer("LINECOUNT", true, 0);
    if (config.pixelCount < 1) bad("PIXELCOUNT must be positive");
    if (config.lineCount < 1) bad("LINECOUNT must be positive");
    const long long mode = integer("FRAMEMODE", false, 0);
    if (mode < 0 || mode > 2) bad("FRAMEMODE must be 0 (top), 1 (bottom) or 2 (split)");
    config.frameMode = static_cast<FrameMode>(mode);
    const long long sample = integer("SAMPLEMODE", false, 0);
    if (sample != 0 && sample != 1) bad("SAMPLEMODE must be 0 (16-bit) or 1 (HDR, 32-bit)");
    config.hdr = sample == 1;
    return config;
}

FrameLayout frameLayout(const ArchonConfig& config) {
    FrameLayout layout;
    const std::size_t n = config.taps.size();
    const bool split = config.frameMode == FrameMode::Split;
    const bool twoRows = split && n > 1;
    const std::size_t first = twoRows ? (n + 1) / 2 : n;   // taps in the first row (FITS rows from 1)
    for (std::size_t i = 0; i < n; ++i) {
        TapBlock b;
        b.tap = i;
        const bool secondHalf = i >= first;
        b.x0 = static_cast<long long>(secondHalf ? i - first : i) * config.pixelCount;
        b.y0 = twoRows && secondHalf ? config.lineCount : 0;
        b.width = config.pixelCount;
        b.height = config.lineCount;
        b.flipX = config.taps[i].rightToLeft;
        // The Archon's "top" is the start of its frame buffer, which the
        // Archon GUI saves as FITS row 1 (and draws at the top of its
        // window). Lines therefore run up from FITS row 1, except in bottom
        // mode and in the second half of split mode, which start at the
        // last row and work down.
        b.flipY = split ? secondHalf : config.frameMode == FrameMode::Bottom;
        layout.blocks.push_back(b);
    }
    layout.width = static_cast<long long>(first) * config.pixelCount;
    layout.height = (twoRows ? 2 : 1) * config.lineCount;
    return layout;
}

std::vector<std::string> checkFrame(const ArchonConfig& config, const FrameLayout& layout, long long width,
                                    long long height, int bitsPerPixel) {
    std::vector<std::string> problems;
    if (width != layout.width || height != layout.height)
        problems.push_back("the configuration makes " + std::to_string(layout.width) + " × " +
                           std::to_string(layout.height) + " frames, but the image is " + std::to_string(width) +
                           " × " + std::to_string(height));
    if (config.hdr && bitsPerPixel != 32)
        problems.push_back("SAMPLEMODE = 1 (HDR) gives 32-bit pixels, but the image is not 32-bit unsigned");
    else if (!config.hdr && bitsPerPixel != 16)
        problems.push_back("SAMPLEMODE = 0 gives 16-bit pixels, but the image is not 16-bit unsigned");
    return problems;
}

BlockPlacement placement(const TapBlock& block, bool readoutOrder) {
    BlockPlacement p;
    const bool flipX = block.flipX && !readoutOrder;
    const bool flipY = block.flipY && !readoutOrder;
    p.a = flipX ? -1.0 : 1.0;
    p.d = flipY ? -1.0 : 1.0;
    p.tx = static_cast<double>(flipX ? block.x0 + block.width - 1 : block.x0);
    p.ty = static_cast<double>(flipY ? block.y0 + block.height - 1 : block.y0);
    return p;
}

BlockPlacement flipFrameY(BlockPlacement p, long long frameHeight) {
    p.d = -p.d;
    p.ty = static_cast<double>(frameHeight - 1) - p.ty;
    return p;
}

} // namespace fv::plugins::archon
