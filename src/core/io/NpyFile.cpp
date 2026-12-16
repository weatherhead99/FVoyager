#include "fv/core/io/NpyFile.h"

#include "fv/core/remote/ArrayCodec.h"

#include <array>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string_view>
#include <utility>

namespace fv::io {

namespace {

constexpr std::array<unsigned char, 6> kMagic = {0x93, 'N', 'U', 'M', 'P', 'Y'};
// numpy itself refuses headers over 10000 bytes unless told otherwise; allow
// more, but not so much that a corrupt length makes us read the whole file.
constexpr std::size_t kMaxHeaderBytes = 1 << 20;

std::uint32_t readLittleEndian(const unsigned char* p, int bytes) {
    std::uint32_t value = 0;
    for (int i = bytes; i-- > 0;) value = (value << 8) | p[i];
    return value;
}

/// Where the header dict starts and the data begin; throws for a bad
/// magic string, unknown version or too short input.
struct Preamble {
    int major = 0;
    int minor = 0;
    std::size_t textStart = 0;
    std::size_t dataOffset = 0;
};

Preamble readPreamble(const unsigned char* b, std::size_t size) {
    if (size < 10 || std::memcmp(b, kMagic.data(), kMagic.size()) != 0)
        throw NpyError("not a NumPy .npy file (no \\x93NUMPY magic string)");
    Preamble p;
    p.major = b[6];
    p.minor = b[7];
    std::size_t length = 0;
    if (p.major == 1) {
        length = readLittleEndian(b + 8, 2);
        p.textStart = 10;
    } else if (p.major == 2 || p.major == 3) {
        if (size < 12) throw NpyError("truncated .npy header");
        length = readLittleEndian(b + 8, 4);
        p.textStart = 12;
    } else {
        throw NpyError("unsupported .npy format version " + std::to_string(p.major) + "." +
                       std::to_string(p.minor));
    }
    if (length > kMaxHeaderBytes) throw NpyError(".npy header is implausibly long (" + std::to_string(length) + " bytes)");
    p.dataOffset = p.textStart + length;
    return p;
}

/// Parser for the header: a Python dict literal such as
///   {'descr': '<f8', 'fortran_order': False, 'shape': (3, 4), }
class HeaderParser {
public:
    explicit HeaderParser(std::string_view text) : s_(text) {}

    void parse(NpyHeader& h) {
        bool haveDescr = false, haveOrder = false, haveShape = false;
        expect('{');
        while (!at('}')) {
            const std::string key = parseString();
            expect(':');
            if (key == "descr") {
                if (at('[')) throw NpyError("structured arrays (record dtypes) are not supported");
                h.descr = parseString();
                haveDescr = true;
            } else if (key == "fortran_order") {
                h.fortranOrder = parseBool();
                haveOrder = true;
            } else if (key == "shape") {
                h.shape = parseShape();
                haveShape = true;
            } else {
                throw error("unexpected key '" + key + "'");
            }
            if (!consume(',')) break;
        }
        expect('}');
        if (!haveDescr || !haveOrder || !haveShape)
            throw error("missing 'descr', 'fortran_order' or 'shape'");
    }

private:
    NpyError error(const std::string& what) const {
        return NpyError("malformed .npy header (" + what + "): " + std::string(s_));
    }

    void skipSpace() {
        while (pos_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[pos_]))) ++pos_;
    }
    bool at(char c) {
        skipSpace();
        return pos_ < s_.size() && s_[pos_] == c;
    }
    bool consume(char c) {
        if (!at(c)) return false;
        ++pos_;
        return true;
    }
    void expect(char c) {
        if (!consume(c)) throw error(std::string("expected '") + c + "'");
    }

    std::string parseString() {
        skipSpace();
        if (pos_ >= s_.size() || (s_[pos_] != '\'' && s_[pos_] != '"')) throw error("expected a string");
        const char quote = s_[pos_++];
        const std::size_t end = s_.find(quote, pos_);
        if (end == std::string_view::npos) throw error("unterminated string");
        std::string out(s_.substr(pos_, end - pos_));
        pos_ = end + 1;
        return out;
    }

    bool parseBool() {
        skipSpace();
        for (const auto& [word, value] : {std::pair{std::string_view("True"), true}, {"False", false}}) {
            if (s_.substr(pos_, word.size()) == word) {
                pos_ += word.size();
                return value;
            }
        }
        throw error("expected True or False");
    }

    std::vector<std::uint64_t> parseShape() {
        std::vector<std::uint64_t> shape;
        expect('(');
        while (!at(')')) {
            std::uint64_t n = 0;
            const std::size_t start = pos_;
            while (pos_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[pos_]))) {
                const auto digit = static_cast<std::uint64_t>(s_[pos_] - '0');
                if (n > (std::numeric_limits<std::uint64_t>::max() - digit) / 10) throw error("dimension too large");
                n = n * 10 + digit;
                ++pos_;
            }
            if (pos_ == start) throw error("expected a dimension");
            if (pos_ < s_.size() && s_[pos_] == 'L') ++pos_;   // Python 2 long
            shape.push_back(n);
            if (!consume(',')) break;
        }
        expect(')');
        return shape;
    }

    std::string_view s_;
    std::size_t pos_ = 0;
};

std::string numpyTypeName(dip::DataType t) {
    if (t == dip::DT_BIN) return "bool";
    if (t == dip::DT_UINT8) return "uint8";
    if (t == dip::DT_UINT16) return "uint16";
    if (t == dip::DT_UINT32) return "uint32";
    if (t == dip::DT_UINT64) return "uint64";
    if (t == dip::DT_SINT8) return "int8";
    if (t == dip::DT_SINT16) return "int16";
    if (t == dip::DT_SINT32) return "int32";
    if (t == dip::DT_SINT64) return "int64";
    if (t == dip::DT_SFLOAT) return "float32";
    if (t == dip::DT_DFLOAT) return "float64";
    if (t == dip::DT_SCOMPLEX) return "complex64";
    if (t == dip::DT_DCOMPLEX) return "complex128";
    return t.Name();
}

std::string byteOrderName(char order) {
    switch (order) {
    case '<': return "little-endian";
    case '>': return "big-endian";
    case '=': return "native byte order";
    default: return "single bytes";
    }
}

std::string shapeText(const std::vector<std::uint64_t>& shape) {
    std::string out = "(";
    for (std::size_t i = 0; i < shape.size(); ++i) out += (i ? ", " : "") + std::to_string(shape[i]);
    if (shape.size() == 1) out += ",";
    return out + ")";
}

std::string systemError(const std::string& what, const std::string& path) {
    return what + " " + path + ": " + std::strerror(errno);
}

} // namespace

NpyHeader parseNpyHeader(const void* data, std::size_t size) {
    const auto* b = static_cast<const unsigned char*>(data);
    const Preamble p = readPreamble(b, size);
    if (size < p.dataOffset) throw NpyError("truncated .npy header");
    NpyHeader h;
    h.majorVersion = p.major;
    h.minorVersion = p.minor;
    h.dataOffset = p.dataOffset;
    std::string_view text(reinterpret_cast<const char*>(b + p.textStart), p.dataOffset - p.textStart);
    while (!text.empty() && (text.back() == '\n' || text.back() == ' ' || text.back() == '\0')) text.remove_suffix(1);
    HeaderParser(text).parse(h);
    return h;
}

// --- NpyFile -----------------------------------------------------------------

struct NpyFile::Impl {
    std::string path;
    NpyHeader header;
    dip::DataType type;
    std::uint64_t dataBytes = 0;
    std::vector<ImageFileEntry> entries;
};

NpyFile::NpyFile(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
NpyFile::NpyFile(NpyFile&&) noexcept = default;
NpyFile& NpyFile::operator=(NpyFile&&) noexcept = default;
NpyFile::~NpyFile() = default;

bool NpyFile::isNpy(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::array<unsigned char, kMagic.size()> start{};
    if (!in.read(reinterpret_cast<char*>(start.data()), static_cast<std::streamsize>(start.size()))) return false;
    return start == kMagic;
}

NpyFile NpyFile::open(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw NpyError(systemError("cannot open", path));

    std::vector<unsigned char> bytes(12);
    in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    bytes.resize(static_cast<std::size_t>(in.gcount()));
    const Preamble preamble = readPreamble(bytes.data(), bytes.size());
    bytes.resize(preamble.dataOffset);
    in.clear();
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
        throw NpyError(path + ": truncated .npy header");

    auto impl = std::make_unique<Impl>();
    impl->path = path;
    impl->header = parseNpyHeader(bytes.data(), bytes.size());
    try {
        impl->type = remote::dataTypeFromTypestr(impl->header.descr);
    } catch (const remote::ArrayError& e) {
        throw NpyError(path + ": " + e.what());
    }

    // Data size, checked against the file so a truncated file fails here
    // rather than when the pixels are read.
    std::uint64_t count = 1;
    for (std::uint64_t n : impl->header.shape) {
        if (n != 0 && count > std::numeric_limits<std::uint64_t>::max() / n)
            throw NpyError(path + ": array size overflows");
        count *= n;
    }
    const std::uint64_t item = impl->type.SizeOf();
    if (count > std::numeric_limits<std::uint64_t>::max() / item) throw NpyError(path + ": array size overflows");
    impl->dataBytes = count * item;
    std::error_code ec;
    const std::uintmax_t fileSize = std::filesystem::file_size(path, ec);
    if (!ec && fileSize < impl->header.dataOffset + impl->dataBytes)
        throw NpyError(path + ": file is truncated: the array needs " + std::to_string(impl->dataBytes) +
                       " bytes of data, the file has " +
                       std::to_string(fileSize > impl->header.dataOffset ? fileSize - impl->header.dataOffset : 0));

    ImageFileEntry entry;
    entry.index = 0;
    entry.kind = FitsHduKind::Image;
    for (std::size_t i = impl->header.shape.size(); i-- > 0;)   // x first, like NAXISn
        entry.axes.push_back(static_cast<long long>(impl->header.shape[i]));
    entry.pixelType = numpyTypeName(impl->type);
    entry.kindName = "array";
    impl->entries.push_back(std::move(entry));
    return NpyFile(std::move(impl));
}

const std::string& NpyFile::path() const { return impl_->path; }

const std::vector<ImageFileEntry>& NpyFile::hdus() const { return impl_->entries; }

const NpyHeader& NpyFile::header() const { return impl_->header; }

Metadata NpyFile::readHeader(int hdu) {
    if (hdu != 0) throw NpyError("a .npy file holds a single array; there is no entry " + std::to_string(hdu));
    const NpyHeader& h = impl_->header;
    Metadata m;
    m.append({"FORMAT", "NumPy .npy " + std::to_string(h.majorVersion) + "." + std::to_string(h.minorVersion), ""});
    m.append({"DTYPE", h.descr,
              numpyTypeName(impl_->type) + (h.descr.empty() ? "" : ", " + byteOrderName(h.descr.front()))});
    m.append({"SHAPE", shapeText(h.shape), "numpy order: ..., rows, columns"});
    m.append({"FORTRAN_ORDER", h.fortranOrder ? "True" : "False", h.fortranOrder ? "column-major" : "row-major (C)"});
    m.append({"ORIGIN", "lower", "row 0 is shown at the bottom, as fv.show(origin='lower')"});
    return m;
}

std::shared_ptr<ImageDocument> NpyFile::readImage(int hdu) {
    if (hdu != 0) throw NpyError("a .npy file holds a single array; there is no entry " + std::to_string(hdu));
    const NpyHeader& h = impl_->header;
    if (!impl_->entries.front().hasImageData())
        throw NpyError(impl_->path + ": the array " + shapeText(h.shape) + " has no image data");
    if (impl_->dataBytes > static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max()) ||
        impl_->dataBytes > std::numeric_limits<std::size_t>::max())
        throw NpyError(impl_->path + ": array too large to read");
    const auto bytes = static_cast<std::size_t>(impl_->dataBytes);

    // operator new[] alignment suits every numpy item size, and the data
    // offset is a multiple of 64, so ArrayCodec can share the buffer.
    std::shared_ptr<std::byte[]> buffer(new std::byte[bytes]);
    std::ifstream in(impl_->path, std::ios::binary);
    if (!in) throw NpyError(systemError("cannot open", impl_->path));
    in.seekg(static_cast<std::streamoff>(h.dataOffset));
    if (!in.read(reinterpret_cast<char*>(buffer.get()), static_cast<std::streamsize>(bytes)))
        throw NpyError(impl_->path + ": file is truncated");

    remote::ArraySpec spec;
    spec.dtype = h.descr;
    spec.shape = h.shape;
    spec.origin = remote::Origin::Lower;
    if (h.fortranOrder) {   // column-major: the first axis varies fastest
        std::int64_t stride = static_cast<std::int64_t>(impl_->type.SizeOf());
        for (std::uint64_t n : h.shape) {
            spec.strides.push_back(stride);
            stride *= static_cast<std::int64_t>(n);
        }
    }

    dip::Image image;
    try {
        image = remote::decodeArray(spec, std::shared_ptr<void>(buffer, buffer.get()), buffer.get(), bytes);
    } catch (const remote::ArrayError& e) {
        throw NpyError(impl_->path + ": " + e.what());
    }
    return std::make_shared<ImageDocument>(std::move(image), readHeader(0), Provenance{impl_->path, -1, {}});
}

} // namespace fv::io
