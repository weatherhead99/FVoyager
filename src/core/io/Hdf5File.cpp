#include "fv/core/io/Hdf5File.h"

#include <hdf5.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <exception>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <sstream>
#include <string_view>
#include <utility>

namespace fv::io {

namespace {

constexpr std::array<unsigned char, 8> kSignature = {0x89, 'H', 'D', 'F', '\r', '\n', 0x1a, '\n'};
constexpr hid_t kInvalid = -1;
/// Attribute arrays longer than this are summarised, not printed.
constexpr hssize_t kMaxAttributeValues = 4096;
constexpr std::size_t kShownAttributeValues = 16;

// --- HDF5 plumbing ------------------------------------------------------------

/// Owns an HDF5 identifier and closes it on scope exit.
class Id {
public:
    using Closer = herr_t (*)(hid_t);
    Id() = default;
    Id(hid_t id, Closer close) : id_(id), close_(close) {}
    Id(Id&& other) noexcept : id_(std::exchange(other.id_, kInvalid)), close_(other.close_) {}
    Id& operator=(Id&& other) noexcept {
        if (this != &other) {
            reset();
            id_ = std::exchange(other.id_, kInvalid);
            close_ = other.close_;
        }
        return *this;
    }
    Id(const Id&) = delete;
    Id& operator=(const Id&) = delete;
    ~Id() { reset(); }

    hid_t get() const { return id_; }
    bool valid() const { return id_ >= 0; }
    void reset() {
        if (id_ >= 0 && close_) close_(id_);
        id_ = kInvalid;
    }

private:
    hid_t id_ = kInvalid;
    Closer close_ = nullptr;
};

/// Silences HDF5's automatic printing of error stacks while it lives (the
/// errors become exception messages instead), restoring the previous handler.
class QuietErrors {
public:
    QuietErrors() {
        H5Eget_auto2(H5E_DEFAULT, &func_, &data_);
        H5Eset_auto2(H5E_DEFAULT, nullptr, nullptr);
    }
    ~QuietErrors() { H5Eset_auto2(H5E_DEFAULT, func_, data_); }
    QuietErrors(const QuietErrors&) = delete;
    QuietErrors& operator=(const QuietErrors&) = delete;

private:
    H5E_auto2_t func_ = nullptr;
    void* data_ = nullptr;
};

herr_t collectError(unsigned /*n*/, const H5E_error2_t* error, void* data) {
    auto* lines = static_cast<std::vector<std::string>*>(data);
    if (error && error->desc && *error->desc) {
        std::string line = error->desc;
        if (std::find(lines->begin(), lines->end(), line) == lines->end()) lines->push_back(std::move(line));
    }
    return 0;
}

/// Throws Hdf5Error: `context` plus the messages on HDF5's error stack.
[[noreturn]] void fail(const std::string& context) {
    std::vector<std::string> lines;
    H5Ewalk2(H5E_DEFAULT, H5E_WALK_DOWNWARD, collectError, &lines);
    H5Eclear2(H5E_DEFAULT);
    std::string message = context;
    for (const std::string& line : lines) message += "\n  " + line;
    if (message.find("filter") != std::string::npos)
        message += "\nThe data may use a compression filter (e.g. Blosc, LZ4, bitshuffle) that this HDF5 "
                   "library lacks; install the filter plugin and set HDF5_PLUGIN_PATH to its folder.";
    throw Hdf5Error(message);
}

Id checked(hid_t id, Id::Closer close, const std::string& context) {
    if (id < 0) fail(context);
    return Id(id, close);
}

void checked(herr_t status, const std::string& context) {
    if (status < 0) fail(context);
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

std::string memberName(hid_t type, unsigned index) {
    char* name = H5Tget_member_name(type, index);
    std::string out = name ? name : "";
    H5free_memory(name);
    return out;
}

std::string tupleText(const std::vector<hsize_t>& dims) {
    std::string out = "(";
    for (std::size_t i = 0; i < dims.size(); ++i) out += (i ? ", " : "") + std::to_string(dims[i]);
    if (dims.size() == 1) out += ",";
    return out + ")";
}

// --- types ----------------------------------------------------------------------

/// How a dataset's type maps to pixels.
struct Pixel {
    bool image = false;
    dip::DataType type;
    std::string typeName;   ///< e.g. "uint16", "complex64", "float16"
    std::string kind;       ///< not an image: what it is, e.g. "string"
    std::string realName;   ///< complex compounds: member names
    std::string imagName;
};

Pixel integerPixel(std::size_t bytes, bool isSigned) {
    Pixel p;
    p.image = true;
    switch (bytes) {
    case 1: p.type = isSigned ? dip::DT_SINT8 : dip::DT_UINT8; break;
    case 2: p.type = isSigned ? dip::DT_SINT16 : dip::DT_UINT16; break;
    case 4: p.type = isSigned ? dip::DT_SINT32 : dip::DT_UINT32; break;
    case 8: p.type = isSigned ? dip::DT_SINT64 : dip::DT_UINT64; break;
    default:
        p.image = false;
        p.kind = std::to_string(bytes * 8) + "-bit integer";
        return p;
    }
    p.typeName = std::string(isSigned ? "int" : "uint") + std::to_string(bytes * 8);
    return p;
}

/// h5py stores bool as an int8 enum {FALSE = 0, TRUE = 1}.
bool isBoolEnum(hid_t type) {
    if (H5Tget_nmembers(type) != 2) return false;
    const std::string a = lower(memberName(type, 0)), b = lower(memberName(type, 1));
    return (a == "false" && b == "true") || (a == "true" && b == "false");
}

bool isRealName(const std::string& n) { return n == "r" || n == "re" || n == "real"; }
bool isImagName(const std::string& n) { return n == "i" || n == "im" || n == "imag" || n == "imaginary"; }

Pixel classify(hid_t type) {
    Pixel p;
    const std::size_t size = H5Tget_size(type);
    switch (H5Tget_class(type)) {
    case H5T_INTEGER: return integerPixel(size, H5Tget_sign(type) == H5T_SGN_2);
    case H5T_FLOAT:
        // HDF5 converts any float size, so float16 is read as float32 and
        // long double as float64.
        p.image = true;
        p.type = size <= 4 ? dip::DT_SFLOAT : dip::DT_DFLOAT;
        p.typeName = "float" + std::to_string(size * 8);
        return p;
    case H5T_ENUM: {
        if (isBoolEnum(type)) {
            p.image = true;
            p.type = dip::DT_BIN;
            p.typeName = "bool";
            return p;
        }
        Id base(H5Tget_super(type), H5Tclose);
        if (!base.valid()) break;
        p = integerPixel(H5Tget_size(base.get()), H5Tget_sign(base.get()) == H5T_SGN_2);
        if (p.image) p.typeName = "enum " + p.typeName;
        return p;
    }
    case H5T_COMPOUND: {
        // Complex numbers: two floats of the same size named r/i (h5py) or
        // real/imag (MATLAB), in either order.
        if (H5Tget_nmembers(type) == 2 && H5Tget_member_class(type, 0) == H5T_FLOAT &&
            H5Tget_member_class(type, 1) == H5T_FLOAT) {
            const std::string n0 = memberName(type, 0), n1 = memberName(type, 1);
            Id t0(H5Tget_member_type(type, 0), H5Tclose), t1(H5Tget_member_type(type, 1), H5Tclose);
            const std::size_t s0 = H5Tget_size(t0.get()), s1 = H5Tget_size(t1.get());
            const bool forward = isRealName(lower(n0)) && isImagName(lower(n1));
            const bool reverse = isImagName(lower(n0)) && isRealName(lower(n1));
            if (s0 == s1 && (forward || reverse)) {
                p.image = true;
                p.type = s0 <= 4 ? dip::DT_SCOMPLEX : dip::DT_DCOMPLEX;
                p.typeName = "complex" + std::to_string(s0 * 16);
                p.realName = forward ? n0 : n1;
                p.imagName = forward ? n1 : n0;
                return p;
            }
        }
        p.kind = "compound";
        return p;
    }
    case H5T_STRING: p.kind = "string"; return p;
    case H5T_REFERENCE: p.kind = "reference"; return p;
    case H5T_VLEN: p.kind = "variable-length"; return p;
    case H5T_ARRAY: p.kind = "array type"; return p;
    case H5T_OPAQUE: p.kind = "opaque"; return p;
    case H5T_BITFIELD: p.kind = "bitfield"; return p;
    case H5T_TIME: p.kind = "time"; return p;
    default: break;
    }
    p.kind = "unknown type";
    return p;
}

hid_t nativeType(dip::DataType t) {
    if (t == dip::DT_BIN || t == dip::DT_UINT8) return H5T_NATIVE_UINT8;
    if (t == dip::DT_UINT16) return H5T_NATIVE_UINT16;
    if (t == dip::DT_UINT32) return H5T_NATIVE_UINT32;
    if (t == dip::DT_UINT64) return H5T_NATIVE_UINT64;
    if (t == dip::DT_SINT8) return H5T_NATIVE_INT8;
    if (t == dip::DT_SINT16) return H5T_NATIVE_INT16;
    if (t == dip::DT_SINT32) return H5T_NATIVE_INT32;
    if (t == dip::DT_SINT64) return H5T_NATIVE_INT64;
    if (t == dip::DT_SFLOAT) return H5T_NATIVE_FLOAT;
    return H5T_NATIVE_DOUBLE;
}

/// The in-memory type to read `fileType` as, matching dip's layout for `p`.
Id memoryType(hid_t fileType, const Pixel& p) {
    if (p.type.IsComplex()) {
        const bool single = p.type == dip::DT_SCOMPLEX;
        const std::size_t part = single ? sizeof(float) : sizeof(double);
        Id t = checked(H5Tcreate(H5T_COMPOUND, 2 * part), H5Tclose, "creating complex type");
        const hid_t member = single ? H5T_NATIVE_FLOAT : H5T_NATIVE_DOUBLE;
        checked(H5Tinsert(t.get(), p.realName.c_str(), 0, member), "creating complex type");
        checked(H5Tinsert(t.get(), p.imagName.c_str(), part, member), "creating complex type");
        return t;
    }
    if (H5Tget_class(fileType) == H5T_ENUM)   // the enum's raw values in native byte order
        return checked(H5Tget_native_type(fileType, H5T_DIR_ASCEND), H5Tclose, "reading enum type");
    return checked(H5Tcopy(nativeType(p.type)), H5Tclose, "copying native type");
}

/// "uint16, big-endian", "string", "compound {a, b}", ...
std::string typeDescription(hid_t type) {
    const Pixel p = classify(type);
    std::string out = p.image ? p.typeName : p.kind;
    const H5T_class_t cls = H5Tget_class(type);
    if ((cls == H5T_INTEGER || cls == H5T_FLOAT) && H5Tget_size(type) > 1) {
        const H5T_order_t order = H5Tget_order(type);
        if (order == H5T_ORDER_BE) out += ", big-endian";
        else if (order == H5T_ORDER_LE) out += ", little-endian";
    }
    if (cls == H5T_COMPOUND) {
        out += " {";
        const int n = H5Tget_nmembers(type);
        for (int i = 0; i < n; ++i) out += (i ? ", " : "") + memberName(type, static_cast<unsigned>(i));
        out += "}";
    }
    if (cls == H5T_STRING && H5Tis_variable_str(type) <= 0) out += "[" + std::to_string(H5Tget_size(type)) + "]";
    return out;
}

// --- attributes ---------------------------------------------------------------

template <typename T>
std::string listText(const std::vector<T>& values) {
    std::ostringstream out;
    out.precision(10);
    if (values.size() == 1) {
        out << values[0];
        return out.str();
    }
    out << "[";
    for (std::size_t i = 0; i < values.size() && i < kShownAttributeValues; ++i) out << (i ? ", " : "") << values[i];
    if (values.size() > kShownAttributeValues) out << ", … (" << values.size() << " values)";
    out << "]";
    return out.str();
}

std::vector<std::string> readStrings(hid_t attr, hid_t type, hid_t space, std::size_t count) {
    std::vector<std::string> out;
    if (H5Tis_variable_str(type) > 0) {
        std::vector<char*> buffer(count, nullptr);
        Id mem = checked(H5Tcopy(type), H5Tclose, "copying string type");
        checked(H5Aread(attr, mem.get(), buffer.data()), "reading string attribute");
        for (char* s : buffer) out.emplace_back(s ? s : "");
#if H5_VERSION_GE(1, 12, 0)
        H5Treclaim(mem.get(), space, H5P_DEFAULT, buffer.data());
#else
        H5Dvlen_reclaim(mem.get(), space, H5P_DEFAULT, buffer.data());
#endif
        return out;
    }
    const std::size_t size = H5Tget_size(type);
    std::vector<char> buffer(size * count + 1, '\0');
    Id mem = checked(H5Tcopy(type), H5Tclose, "copying string type");
    checked(H5Aread(attr, mem.get(), buffer.data()), "reading string attribute");
    for (std::size_t i = 0; i < count; ++i) {
        std::string s(buffer.data() + i * size, size);
        s = s.substr(0, s.find('\0'));
        s.erase(s.find_last_not_of(' ') + 1);
        out.push_back(std::move(s));
    }
    return out;
}

/// An attribute's value as text, and a short description of its type.
std::pair<std::string, std::string> attributeText(hid_t attr) {
    Id type = checked(H5Aget_type(attr), H5Tclose, "reading attribute type");
    Id space = checked(H5Aget_space(attr), H5Sclose, "reading attribute shape");
    const hssize_t n = H5Sget_simple_extent_npoints(space.get());
    std::string description = typeDescription(type.get());
    if (n > 1) description += " × " + std::to_string(n);
    if (n <= 0) return {"", description};
    if (n > kMaxAttributeValues) return {"(" + std::to_string(n) + " values)", description};
    const auto count = static_cast<std::size_t>(n);

    switch (H5Tget_class(type.get())) {
    case H5T_STRING: {
        const std::vector<std::string> strings = readStrings(attr, type.get(), space.get(), count);
        if (strings.size() == 1) return {strings[0], description};
        std::string joined = "[";
        for (std::size_t i = 0; i < strings.size() && i < kShownAttributeValues; ++i)
            joined += (i ? ", '" : "'") + strings[i] + "'";
        if (strings.size() > kShownAttributeValues) joined += ", …";
        return {joined + "]", description};
    }
    case H5T_INTEGER:
        if (H5Tget_sign(type.get()) == H5T_SGN_2) {
            std::vector<long long> values(count);
            checked(H5Aread(attr, H5T_NATIVE_LLONG, values.data()), "reading attribute");
            return {listText(values), description};
        } else {
            std::vector<unsigned long long> values(count);
            checked(H5Aread(attr, H5T_NATIVE_ULLONG, values.data()), "reading attribute");
            return {listText(values), description};
        }
    case H5T_FLOAT: {
        std::vector<double> values(count);
        checked(H5Aread(attr, H5T_NATIVE_DOUBLE, values.data()), "reading attribute");
        return {listText(values), description};
    }
    case H5T_ENUM: {
        Id mem = checked(H5Tget_native_type(type.get(), H5T_DIR_ASCEND), H5Tclose, "reading enum type");
        const std::size_t size = H5Tget_size(mem.get());
        std::vector<unsigned char> raw(size * count);
        checked(H5Aread(attr, mem.get(), raw.data()), "reading attribute");
        std::vector<std::string> names;
        for (std::size_t i = 0; i < count; ++i) {
            char name[256] = {};
            names.emplace_back(H5Tenum_nameof(mem.get(), raw.data() + i * size, name, sizeof name) >= 0 ? name : "?");
        }
        H5Eclear2(H5E_DEFAULT);
        return {listText(names), description};
    }
    default: return {"(" + description + ")", description};
    }
}

/// The value of a string attribute, or empty if it is missing or not text.
std::string stringAttribute(hid_t object, const char* name) {
    if (H5Aexists(object, name) <= 0) {
        H5Eclear2(H5E_DEFAULT);
        return {};
    }
    try {
        Id attr = checked(H5Aopen(object, name, H5P_DEFAULT), H5Aclose, "opening attribute");
        Id type = checked(H5Aget_type(attr.get()), H5Tclose, "reading attribute type");
        if (H5Tget_class(type.get()) != H5T_STRING) return {};
        return attributeText(attr.get()).first;
    } catch (const Hdf5Error&) {
        return {};
    }
}

bool hasAttribute(hid_t object, const char* name) {
    const htri_t exists = H5Aexists(object, name);
    if (exists < 0) H5Eclear2(H5E_DEFAULT);
    return exists > 0;
}

struct AttributeScan {
    Metadata* metadata = nullptr;
    std::exception_ptr error;
};

herr_t appendAttribute(hid_t location, const char* name, const H5A_info_t* /*info*/, void* data) {
    auto* scan = static_cast<AttributeScan*>(data);
    try {
        Id attr = checked(H5Aopen(location, name, H5P_DEFAULT), H5Aclose, std::string("opening attribute ") + name);
        auto [value, description] = attributeText(attr.get());
        scan->metadata->append({name, std::move(value), std::move(description)});
    } catch (const Hdf5Error& e) {   // one unreadable attribute must not hide the rest
        scan->metadata->append({name, "(unreadable)", e.what()});
    } catch (...) {
        scan->error = std::current_exception();
        return -1;
    }
    return 0;
}

void appendAttributes(hid_t object, Metadata& metadata) {
    AttributeScan scan{&metadata, nullptr};
    hsize_t index = 0;
    const herr_t status = H5Aiterate2(object, H5_INDEX_NAME, H5_ITER_NATIVE, &index, appendAttribute, &scan);
    if (scan.error) std::rethrow_exception(scan.error);
    if (status < 0) fail("listing attributes");
}

// --- MATLAB -------------------------------------------------------------------

bool isNumericMatlabClass(const std::string& c) {
    static const std::array<std::string_view, 11> numeric = {"double", "single", "int8",   "uint8",  "int16", "uint16",
                                                              "int32",  "uint32", "int64",  "uint64", "logical"};
    return std::find(numeric.begin(), numeric.end(), c) != numeric.end();
}

// --- scanning -----------------------------------------------------------------

/// Per entry, what is needed to read it again.
struct EntryInfo {
    std::string objectPath;          ///< relative to the root, as H5Oopen takes it
    bool dataset = false;
    Pixel pixel;
    std::string matlabClass;
    std::vector<hsize_t> dims;       ///< HDF5 order, slowest first
};

struct Scan {
    bool matlab = false;
    std::vector<ImageFileEntry> entries;
    std::vector<EntryInfo> info;
    std::vector<std::string> skipped;   ///< group prefixes ("a/b/") not to descend into
    std::exception_ptr error;
};

void addDataset(Scan& scan, hid_t dataset, const std::string& name) {
    Id type = checked(H5Dget_type(dataset), H5Tclose, "reading type of /" + name);
    Id space = checked(H5Dget_space(dataset), H5Sclose, "reading shape of /" + name);

    EntryInfo info;
    info.objectPath = name;
    info.dataset = true;
    if (H5Sget_simple_extent_type(space.get()) == H5S_SIMPLE) {
        const int rank = H5Sget_simple_extent_ndims(space.get());
        info.dims.resize(static_cast<std::size_t>(std::max(rank, 0)));
        if (rank > 0) H5Sget_simple_extent_dims(space.get(), info.dims.data(), nullptr);
    }
    info.pixel = classify(type.get());

    ImageFileEntry entry;
    entry.index = static_cast<int>(scan.entries.size());
    entry.extName = "/" + name;
    entry.kind = info.pixel.image ? FitsHduKind::Image : FitsHduKind::Other;
    entry.kindName = info.pixel.image ? "dataset" : info.pixel.kind;
    entry.pixelType = info.pixel.typeName;

    if (scan.matlab) {
        info.matlabClass = stringAttribute(dataset, "MATLAB_class");
        if (info.matlabClass == "logical" && info.pixel.image && info.pixel.type.SizeOf() == 1)
            info.pixel.type = dip::DT_BIN;
        if (hasAttribute(dataset, "MATLAB_empty")) {   // the data hold the size of the empty array
            entry.kind = FitsHduKind::Other;
            entry.kindName = "empty " + info.matlabClass;
        } else if (!info.matlabClass.empty() && !isNumericMatlabClass(info.matlabClass)) {
            entry.kind = FitsHduKind::Other;   // char, cell, function_handle, objects
            entry.kindName = info.matlabClass;
        } else {
            entry.kindName = "variable";
        }
        if (!info.matlabClass.empty()) {
            entry.pixelType = info.matlabClass;
            if (info.pixel.type.IsComplex()) entry.pixelType += " (complex)";
        }
        // MATLAB writes its dimensions reversed: dims (N, M) is an M x N
        // matrix, columns (N) along x.
        for (hsize_t d : info.dims) entry.axes.push_back(static_cast<long long>(d));
    } else {
        for (std::size_t i = info.dims.size(); i-- > 0;) entry.axes.push_back(static_cast<long long>(info.dims[i]));
    }

    scan.entries.push_back(std::move(entry));
    scan.info.push_back(std::move(info));
}

/// A MATLAB group that stands for one variable (sparse matrix, object) is
/// listed as an entry without image, and not descended into.
bool addMatlabGroup(Scan& scan, hid_t group, const std::string& name) {
    const std::string matlabClass = stringAttribute(group, "MATLAB_class");
    const bool sparse = hasAttribute(group, "MATLAB_sparse");
    if (!sparse && (matlabClass.empty() || matlabClass == "struct")) return false;   // structs: list the fields

    EntryInfo info;
    info.objectPath = name;
    info.matlabClass = matlabClass;
    ImageFileEntry entry;
    entry.index = static_cast<int>(scan.entries.size());
    entry.extName = "/" + name;
    entry.kind = FitsHduKind::Other;
    entry.kindName = sparse ? "sparse " + matlabClass : matlabClass;
    scan.entries.push_back(std::move(entry));
    scan.info.push_back(std::move(info));
    scan.skipped.push_back(name + "/");
    return true;
}

herr_t visitLink(hid_t group, const char* name, const H5L_info_t* link, void* data) {
    auto* scan = static_cast<Scan*>(data);
    try {
        const std::string path = name;
        if (link->type != H5L_TYPE_HARD) return 0;   // soft and external links may dangle
        for (const std::string& prefix : scan->skipped)
            if (path.compare(0, prefix.size(), prefix) == 0) return 0;
        // MATLAB's storage for cell contents and objects, not variables.
        if (scan->matlab && (path == "#refs#" || path == "#subsystem#")) {
            scan->skipped.push_back(path + "/");
            return 0;
        }

        Id object(H5Oopen(group, name, H5P_DEFAULT), H5Oclose);
        if (!object.valid()) {   // unreadable object: leave it out
            H5Eclear2(H5E_DEFAULT);
            return 0;
        }
        switch (H5Iget_type(object.get())) {
        case H5I_DATASET: addDataset(*scan, object.get(), path); break;
        case H5I_GROUP:
            if (scan->matlab) addMatlabGroup(*scan, object.get(), path);
            break;
        default: break;
        }
    } catch (...) {
        scan->error = std::current_exception();
        return -1;
    }
    return 0;
}

} // namespace

// --- detection ----------------------------------------------------------------

std::string matFileHeaderText(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::array<char, 116> text{};
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    const std::string_view start(text.data(), static_cast<std::size_t>(in.gcount()));
    if (start.substr(0, 6) != "MATLAB") return {};
    std::string out(start);
    out = out.substr(0, out.find('\0'));
    out.erase(out.find_last_not_of(' ') + 1);
    return out;
}

bool Hdf5File::isHdf5(const std::string& path) {
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec) return false;
    std::ifstream in(path, std::ios::binary);
    // The superblock sits at 0 or, after a user block, at 512, 1024, 2048, ...
    for (std::uintmax_t offset = 0; offset + kSignature.size() <= size; offset = offset ? offset * 2 : 512) {
        std::array<unsigned char, kSignature.size()> bytes{};
        in.seekg(static_cast<std::streamoff>(offset));
        if (!in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) return false;
        if (bytes == kSignature) return true;
    }
    return false;
}

// --- Hdf5File -----------------------------------------------------------------

struct Hdf5File::Impl {
    std::string path;
    std::string matHeader;   ///< MAT-file description; empty for plain HDF5
    Id file;
    std::vector<ImageFileEntry> entries;
    std::vector<EntryInfo> info;

    const EntryInfo& entry(int hdu) const {
        if (hdu < 0 || hdu >= static_cast<int>(info.size()))
            throw Hdf5Error(path + ": there is no entry " + std::to_string(hdu));
        return info[static_cast<std::size_t>(hdu)];
    }
};

Hdf5File::Hdf5File(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Hdf5File::Hdf5File(Hdf5File&&) noexcept = default;
Hdf5File& Hdf5File::operator=(Hdf5File&&) noexcept = default;
Hdf5File::~Hdf5File() = default;

Hdf5File Hdf5File::open(const std::string& path) {
    const QuietErrors quiet;
    auto impl = std::make_unique<Impl>();
    impl->path = path;
    impl->matHeader = matFileHeaderText(path);
    impl->file = checked(H5Fopen(path.c_str(), H5F_ACC_RDONLY, H5P_DEFAULT), H5Fclose, "cannot open HDF5 file " + path);

    Scan scan;
    scan.matlab = !impl->matHeader.empty();
    const herr_t status = H5Lvisit(impl->file.get(), H5_INDEX_NAME, H5_ITER_INC, visitLink, &scan);
    if (scan.error) std::rethrow_exception(scan.error);
    if (status < 0) fail("listing the contents of " + path);
    impl->entries = std::move(scan.entries);
    impl->info = std::move(scan.info);
    return Hdf5File(std::move(impl));
}

const std::string& Hdf5File::path() const { return impl_->path; }

std::string Hdf5File::formatName() const { return isMatlab() ? "MATLAB" : "HDF5"; }

bool Hdf5File::isMatlab() const { return !impl_->matHeader.empty(); }

const std::vector<ImageFileEntry>& Hdf5File::hdus() const { return impl_->entries; }

Metadata Hdf5File::readHeader(int hdu) {
    const QuietErrors quiet;
    const EntryInfo& info = impl_->entry(hdu);
    const ImageFileEntry& entry = impl_->entries[static_cast<std::size_t>(hdu)];
    Id object = checked(H5Oopen(impl_->file.get(), info.objectPath.c_str(), H5P_DEFAULT), H5Oclose,
                        "opening " + entry.extName);

    Metadata m;
    m.append({"FORMAT", isMatlab() ? "MATLAB 7.3 MAT-file" : "HDF5", isMatlab() ? impl_->matHeader : ""});
    m.append({"PATH", entry.extName, info.dataset ? "dataset" : "group"});
    if (!info.matlabClass.empty()) m.append({"CLASS", info.matlabClass, "MATLAB class"});

    if (info.dataset) {
        Id type = checked(H5Dget_type(object.get()), H5Tclose, "reading type of " + entry.extName);
        m.append({"TYPE", typeDescription(type.get()), ""});
        if (isMatlab()) {
            std::string size;
            for (std::size_t i = info.dims.size(); i-- > 0;) size += (size.empty() ? "" : " x ") + std::to_string(info.dims[i]);
            m.append({"SIZE", size, "MATLAB size (rows x columns x ...)"});
        } else {
            m.append({"SHAPE", tupleText(info.dims), "HDF5 order: ..., rows, columns"});
        }

        Id plist = checked(H5Dget_create_plist(object.get()), H5Pclose, "reading storage of " + entry.extName);
        switch (H5Pget_layout(plist.get())) {
        case H5D_COMPACT: m.append({"LAYOUT", "compact", ""}); break;
        case H5D_CONTIGUOUS: m.append({"LAYOUT", "contiguous", ""}); break;
        case H5D_CHUNKED: {
            const int rank = H5Pget_chunk(plist.get(), 0, nullptr);
            std::vector<hsize_t> chunk(static_cast<std::size_t>(std::max(rank, 0)));
            if (rank > 0) H5Pget_chunk(plist.get(), rank, chunk.data());
            m.append({"LAYOUT", "chunked", ""});
            m.append({"CHUNKS", tupleText(chunk), "chunk shape"});
            break;
        }
        case H5D_VIRTUAL: m.append({"LAYOUT", "virtual", "assembled from other datasets"}); break;
        default: break;
        }
        const int filters = H5Pget_nfilters(plist.get());
        std::string names;
        for (int i = 0; i < filters; ++i) {
            unsigned flags = 0, config = 0;
            std::size_t elements = 0;
            char name[256] = {};
            H5Pget_filter2(plist.get(), static_cast<unsigned>(i), &flags, &elements, nullptr, sizeof name, name, &config);
            names += (names.empty() ? "" : ", ") + std::string(name);
        }
        if (!names.empty()) m.append({"FILTERS", names, "compression / transformation, in order"});
    }
    appendAttributes(object.get(), m);
    return m;
}

std::shared_ptr<ImageDocument> Hdf5File::readImage(int hdu) {
    const QuietErrors quiet;
    const EntryInfo& info = impl_->entry(hdu);
    const ImageFileEntry& entry = impl_->entries[static_cast<std::size_t>(hdu)];
    if (!entry.hasImageData()) {
        throw Hdf5Error(impl_->path + ": " + entry.extName + " holds no image" +
                        (entry.kindName.empty() ? std::string() : " (" + entry.kindName + ")"));
    }

    Id dataset = checked(H5Dopen2(impl_->file.get(), info.objectPath.c_str(), H5P_DEFAULT), H5Dclose,
                         "opening " + entry.extName);
    Id fileType = checked(H5Dget_type(dataset.get()), H5Tclose, "reading type of " + entry.extName);
    Id memType = memoryType(fileType.get(), info.pixel);

    // Read straight into a dip::Image with normal strides: HDF5's C order
    // (last dimension fastest) is dip's dimension 0.
    const std::size_t rank = info.dims.size();
    dip::UnsignedArray sizes(rank);
    for (std::size_t i = 0; i < rank; ++i) sizes[i] = static_cast<dip::uint>(info.dims[rank - 1 - i]);
    dip::Image image(sizes, 1, info.pixel.type);
    checked(H5Dread(dataset.get(), memType.get(), H5S_ALL, H5S_ALL, H5P_DEFAULT, image.Origin()),
            "reading " + entry.extName + " from " + impl_->path);

    if (isMatlab() && rank >= 2) {
        // Dimension 0 now runs down MATLAB's rows: swap to put columns
        // along x, then flip so row 1 is at the top, as imagesc shows it.
        dip::UnsignedArray order(rank);
        std::iota(order.begin(), order.end(), dip::uint(0));
        std::swap(order[0], order[1]);
        image.PermuteDimensions(order);
        dip::BooleanArray flip(rank, false);
        flip[1] = true;
        image.Mirror(flip);
        dip::Image normal(image.Sizes(), 1, image.DataType());
        normal.Copy(image);
        image = std::move(normal);
    }

    Metadata metadata = readHeader(hdu);
    const std::optional<double> fill = metadata.number("_FillValue");
    auto document = std::make_shared<ImageDocument>(std::move(image), std::move(metadata),
                                                    Provenance{impl_->path, hdu, entry.extName});
    if (fill) document->setBlankValue(*fill);
    return document;
}

} // namespace fv::io
