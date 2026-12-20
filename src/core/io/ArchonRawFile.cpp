#include "fv/core/io/ArchonRawFile.h"

#include <bit>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <utility>

namespace fv::io {

namespace {

// Bounds each side so W x H x 4 cannot overflow; far beyond any detector.
constexpr long long kMaxSide = 1LL << 24;

bool parseCount(std::string_view text, long long& out) {
    if (text.empty()) return false;
    for (char c : text)
        if (c < '0' || c > '9') return false;
    const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), out);
    return ec == std::errc{} && ptr == text.data() + text.size();
}

/// "WxH" with both positive.
bool parseSize(std::string_view text, long long& width, long long& height) {
    const std::size_t x = text.find_first_of("xX");
    if (x == std::string_view::npos) return false;
    return parseCount(text.substr(0, x), width) && parseCount(text.substr(x + 1), height) && width > 0 &&
           height > 0 && width <= kMaxSide && height <= kMaxSide;
}

bool endsWithRaw(std::string_view name) {
    if (name.size() < 4) return false;
    std::string ext(name.substr(name.size() - 4));
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".raw";
}

std::string systemError(const std::string& what, const std::string& path) {
    return what + " " + path + ": " + std::strerror(errno);
}

template <typename T>
void swapBytes(T* data, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
        auto* b = reinterpret_cast<unsigned char*>(data + i);
        for (std::size_t j = 0; j < sizeof(T) / 2; ++j) std::swap(b[j], b[sizeof(T) - 1 - j]);
    }
}

} // namespace

std::optional<ArchonRawName> parseArchonRawName(std::string_view fileName) {
    if (!endsWithRaw(fileName)) return std::nullopt;
    std::string_view base = fileName.substr(0, fileName.size() - 4);

    // The last field after '_', and what comes before it.
    const auto lastField = [](std::string_view s, std::string_view& field) -> std::string_view {
        const std::size_t u = s.rfind('_');
        if (u == std::string_view::npos) {
            field = s;
            return {};
        }
        field = s.substr(u + 1);
        return s.substr(0, u);
    };

    ArchonRawName name;
    std::string_view field;
    std::string_view rest = lastField(base, field);
    long long frame = 0;
    if (parseSize(field, name.width, name.height)) {   // name_WxH.raw
        name.stem = std::string(rest);
        return name;
    }
    if (!parseCount(field, frame) || base.find('_') == std::string_view::npos) return std::nullopt;
    rest = lastField(rest, field);
    if (!parseSize(field, name.width, name.height)) return std::nullopt;
    name.stem = std::string(rest);
    name.frame = frame;
    return name;
}

// --- ArchonRawFile ----------------------------------------------------------

struct ArchonRawFile::Impl {
    std::string path;
    ArchonRawName name;
    int bits = 0;
    std::vector<ImageFileEntry> entries;
};

ArchonRawFile::ArchonRawFile(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
ArchonRawFile::ArchonRawFile(ArchonRawFile&&) noexcept = default;
ArchonRawFile& ArchonRawFile::operator=(ArchonRawFile&&) noexcept = default;
ArchonRawFile::~ArchonRawFile() = default;

bool ArchonRawFile::hasRawExtension(const std::string& path) {
    return endsWithRaw(std::filesystem::path(path).filename().string());
}

ArchonRawFile ArchonRawFile::open(const std::string& path) {
    const std::string fileName = std::filesystem::path(path).filename().string();
    const std::optional<ArchonRawName> name = parseArchonRawName(fileName);
    if (!name)
        throw ArchonRawError(fileName +
                             ": not an Archon GUI frame. Its .raw frames are named name_WxH_N.raw, the only "
                             "place their size is given (raw ADC captures, *_raw.raw, cannot be read yet).");

    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec) throw ArchonRawError("cannot open " + path + ": " + ec.message());
    const auto pixels = static_cast<std::uintmax_t>(name->width) * static_cast<std::uintmax_t>(name->height);
    int bits = 0;
    if (size == pixels * 2)
        bits = 16;
    else if (size == pixels * 4)
        bits = 32;
    else
        throw ArchonRawError(fileName + ": " + std::to_string(size) + " bytes, but a " + std::to_string(name->width) +
                             " × " + std::to_string(name->height) + " frame from its name takes " +
                             std::to_string(pixels * 2) + " (16-bit) or " + std::to_string(pixels * 4) +
                             " (32-bit HDR) bytes");

    auto impl = std::make_unique<Impl>();
    impl->path = path;
    impl->name = *name;
    impl->bits = bits;
    ImageFileEntry entry;
    entry.index = 0;
    entry.kind = FitsHduKind::Image;
    entry.axes = {name->width, name->height};
    entry.pixelType = bits == 16 ? "uint16" : "uint32";
    entry.kindName = "frame";
    impl->entries.push_back(std::move(entry));
    return ArchonRawFile(std::move(impl));
}

const std::string& ArchonRawFile::path() const { return impl_->path; }

const std::vector<ImageFileEntry>& ArchonRawFile::hdus() const { return impl_->entries; }

const ArchonRawName& ArchonRawFile::name() const { return impl_->name; }

int ArchonRawFile::bitsPerPixel() const { return impl_->bits; }

Metadata ArchonRawFile::readHeader(int hdu) {
    if (hdu != 0) throw ArchonRawError("an Archon .raw file holds a single frame; there is no entry " + std::to_string(hdu));
    const ArchonRawName& n = impl_->name;
    Metadata m;
    m.append({"FORMAT", "Archon GUI .raw", "the frame buffer with no header; size from the file name"});
    m.append({"NAXIS1", std::to_string(n.width), "pixels per row (W of _WxH)"});
    m.append({"NAXIS2", std::to_string(n.height), "rows (H of _WxH)"});
    m.append({"PIXTYPE", impl_->bits == 16 ? "uint16" : "uint32",
              impl_->bits == 16 ? "little-endian, from the file size" : "little-endian, HDR words if SAMPLEMODE = 1"});
    if (n.frame) m.append({"FRAMENUM", std::to_string(*n.frame), "N of _N in the file name"});
    m.append({"ORIGIN", "lower", "row 0 is the buffer's first line, FITS row 1, as in the GUI's FITS files"});
    return m;
}

std::shared_ptr<ImageDocument> ArchonRawFile::readImage(int hdu) {
    if (hdu != 0) throw ArchonRawError("an Archon .raw file holds a single frame; there is no entry " + std::to_string(hdu));
    const auto w = static_cast<dip::uint>(impl_->name.width);
    const auto h = static_cast<dip::uint>(impl_->name.height);
    const std::size_t count = w * h;
    const std::size_t bytes = count * static_cast<std::size_t>(impl_->bits / 8);
    if (bytes > static_cast<std::size_t>(std::numeric_limits<std::streamsize>::max()))
        throw ArchonRawError(impl_->path + ": frame too large to read");

    dip::Image image({w, h}, 1, impl_->bits == 16 ? dip::DT_UINT16 : dip::DT_UINT32);
    if (image.Stride(0) != 1 || image.Stride(1) != static_cast<dip::sint>(w))
        throw ArchonRawError("unexpected image strides");
    std::ifstream in(impl_->path, std::ios::binary);
    if (!in) throw ArchonRawError(systemError("cannot open", impl_->path));
    if (!in.read(static_cast<char*>(image.Origin()), static_cast<std::streamsize>(bytes)))
        throw ArchonRawError(impl_->path + ": file is truncated");
    if constexpr (std::endian::native == std::endian::big) {
        if (impl_->bits == 16)
            swapBytes(static_cast<std::uint16_t*>(image.Origin()), count);
        else
            swapBytes(static_cast<std::uint32_t*>(image.Origin()), count);
    }
    return std::make_shared<ImageDocument>(std::move(image), readHeader(0), Provenance{impl_->path, -1, {}});
}

} // namespace fv::io
