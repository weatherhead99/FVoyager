#include "fv/core/io/FitsFile.h"

#include "FitsCommon.h"

#include <fitsio.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <array>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <string_view>

namespace fv::io {

namespace {

using detail::check;
using detail::trim;

/// FITS string values arrive quoted with '' escapes; strip both.
std::string unquote(const std::string& value) {
    if (value.size() < 2 || value.front() != '\'') return value;
    const auto close = value.rfind('\'');
    std::string inner = value.substr(1, close > 0 ? close - 1 : 0);
    std::string out;
    for (std::size_t i = 0; i < inner.size(); ++i) {
        out += inner[i];
        if (inner[i] == '\'' && i + 1 < inner.size() && inner[i + 1] == '\'') ++i;
    }
    const auto last = out.find_last_not_of(' ');
    return last == std::string::npos ? std::string{} : out.substr(0, last + 1);
}

/// Parses fits_hdr2str output (80-character cards) into metadata records.
Metadata parseCards(const char* header, int nkeys);

/// dip::DataType and CFITSIO datatype code for an (equivalent) BITPIX.
struct PixelMapping {
    dip::DataType dipType;
    int fitsType;
    bool isFloat;
};

PixelMapping mappingFor(int equivBitpix) {
    switch (equivBitpix) {
    case BYTE_IMG: return {dip::DT_UINT8, TBYTE, false};
    case SBYTE_IMG: return {dip::DT_SINT8, TSBYTE, false};
    case SHORT_IMG: return {dip::DT_SINT16, TSHORT, false};
    case USHORT_IMG: return {dip::DT_UINT16, TUSHORT, false};
    case LONG_IMG: return {dip::DT_SINT32, TINT, false};
    case ULONG_IMG: return {dip::DT_UINT32, TUINT, false};
    case LONGLONG_IMG: return {dip::DT_SINT64, TLONGLONG, false};
#ifdef ULONGLONG_IMG
    case ULONGLONG_IMG: return {dip::DT_UINT64, TULONGLONG, false};
#endif
    case FLOAT_IMG: return {dip::DT_SFLOAT, TFLOAT, true};
    case DOUBLE_IMG: return {dip::DT_DFLOAT, TDOUBLE, true};
    default: throw FitsError("unsupported BITPIX " + std::to_string(equivBitpix), BAD_BITPIX);
    }
}

std::string fitsPixelTypeName(int equivBitpix) {
    switch (equivBitpix) {
    case BYTE_IMG: return "uint8";
    case SBYTE_IMG: return "int8";
    case SHORT_IMG: return "int16";
    case USHORT_IMG: return "uint16";
    case LONG_IMG: return "int32";
    case ULONG_IMG: return "uint32";
    case LONGLONG_IMG: return "int64";
#ifdef ULONGLONG_IMG
    case ULONGLONG_IMG: return "uint64";
#endif
    case FLOAT_IMG: return "float32";
    case DOUBLE_IMG: return "float64";
    default: return "BITPIX " + std::to_string(equivBitpix);
    }
}

} // namespace

// --- ImageFileEntry (ImageFileEntry) --------------------------------------------

bool ImageFileEntry::hasImageData() const {
    if (kind != EntryKind::Image || axes.empty()) return false;
    for (long long n : axes)
        if (n <= 0) return false;
    return true;
}

std::string ImageFileEntry::pixelTypeName() const {
    if (kind != EntryKind::Image) return {};
    return pixelType.empty() ? fitsPixelTypeName(equivBitpix) : pixelType;
}

std::string ImageFileEntry::describe() const {
    std::ostringstream out;
    out << "[" << index << "]";
    if (!extName.empty()) out << " " << extName;
    switch (kind) {
    case EntryKind::AsciiTable: out << "  ASCII table"; return out.str();
    case EntryKind::BinaryTable: out << "  binary table"; return out.str();
    case EntryKind::Other: out << "  " << kindName; return out.str();
    case EntryKind::Image: break;
    }
    if (!hasImageData()) {
        out << "  (no data)";
        return out.str();
    }
    out << "  ";
    for (std::size_t i = 0; i < axes.size(); ++i) out << (i ? " x " : "") << axes[i];
    out << "  " << pixelTypeName();
    if (compressed) out << "  (compressed)";
    return out.str();
}

// --- FitsFile ----------------------------------------------------------------

struct FitsFile::Impl {
    fitsfile* fptr = nullptr;
    std::string path;
    std::vector<ImageFileEntry> hdus;
    bool unpackedWhole = false;   ///< gzip (or compress, bzip2): CFITSIO holds it whole in memory

    ~Impl() {
        if (fptr) {
            const detail::LibraryGuard guard;
            int status = 0;
            fits_close_file(fptr, &status);
        }
    }

    void moveTo(int hdu) {
        if (hdu < 0 || hdu >= static_cast<int>(hdus.size()))
            throw FitsError("HDU " + std::to_string(hdu) + " does not exist in " + path, BAD_HDU_NUM);
        int status = 0;
        int type = 0;
        fits_movabs_hdu(fptr, hdu + 1, &type, &status);
        check(status, "moving to HDU " + std::to_string(hdu));
    }
};

FitsFile::FitsFile(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
FitsFile::FitsFile(FitsFile&&) noexcept = default;
FitsFile& FitsFile::operator=(FitsFile&&) noexcept = default;
FitsFile::~FitsFile() = default;

FitsFile FitsFile::open(const std::string& path) {
    const detail::LibraryGuard guard;
    auto impl = std::make_unique<Impl>();
    impl->path = path;

    int status = 0;
    fits_open_file(&impl->fptr, path.c_str(), READONLY, &status);
    check(status, "opening " + path);
    {   // gzip 1f 8b, compress 1f 9d, bzip2 "BZh"
        std::ifstream in(path, std::ios::binary);
        unsigned char magic[3] = {};
        in.read(reinterpret_cast<char*>(magic), 3);
        impl->unpackedWhole = in.gcount() == 3 && ((magic[0] == 0x1f && (magic[1] == 0x8b || magic[1] == 0x9d)) ||
                                                   (magic[0] == 'B' && magic[1] == 'Z' && magic[2] == 'h'));
    }

    int count = 0;
    fits_get_num_hdus(impl->fptr, &count, &status);
    check(status, "counting HDUs in " + path);

    for (int i = 0; i < count; ++i) {
        ImageFileEntry info;
        info.index = i;
        int type = 0;
        fits_movabs_hdu(impl->fptr, i + 1, &type, &status);
        check(status, "moving to HDU " + std::to_string(i));

        info.compressed = fits_is_compressed_image(impl->fptr, &status) != 0;
        check(status, "inspecting HDU " + std::to_string(i));

        if (type == IMAGE_HDU || info.compressed) {
            info.kind = EntryKind::Image;
            int naxis = 0;
            fits_get_img_type(impl->fptr, &info.bitpix, &status);
            fits_get_img_equivtype(impl->fptr, &info.equivBitpix, &status);
            fits_get_img_dim(impl->fptr, &naxis, &status);
            if (status == 0 && naxis > 0) {
                std::vector<LONGLONG> sizes(static_cast<std::size_t>(naxis));
                fits_get_img_sizell(impl->fptr, naxis, sizes.data(), &status);
                info.axes.assign(sizes.begin(), sizes.end());
            }
            check(status, "reading image parameters of HDU " + std::to_string(i));
        } else {
            info.kind = type == ASCII_TBL ? EntryKind::AsciiTable : EntryKind::BinaryTable;
            LONGLONG rows = 0;
            fits_get_num_rowsll(impl->fptr, &rows, &status);
            fits_get_num_cols(impl->fptr, &info.tableColumns, &status);
            check(status, "reading table size of HDU " + std::to_string(i));
            info.tableRows = rows;
        }

        char extname[FLEN_VALUE] = {};
        fits_read_key(impl->fptr, TSTRING, "EXTNAME", extname, nullptr, &status);
        if (status == KEY_NO_EXIST) {
            status = 0;
            fits_clear_errmsg();
        }
        check(status, "reading EXTNAME of HDU " + std::to_string(i));
        info.extName = trim(extname);

        impl->hdus.push_back(std::move(info));
    }
    return FitsFile(std::move(impl));
}

const std::string& FitsFile::path() const { return impl_->path; }

const std::vector<ImageFileEntry>& FitsFile::hdus() const { return impl_->hdus; }

Metadata FitsFile::readHeader(int hdu) {
    const detail::LibraryGuard guard;
    impl_->moveTo(hdu);

    // Raw header cards. For tile-compressed images these are the binary-table
    // header, translated below. (fits_convert_hdr2str would do that
    // translation, but fails on valid files whose keywords are not in the
    // order it expects, e.g. LSST test-stand data with BSCALE/BZERO before
    // ZIMAGE.)
    int status = 0;
    char* header = nullptr;
    int nkeys = 0;
    fits_hdr2str(impl_->fptr, 0, nullptr, 0, &header, &nkeys, &status);
    check(status, "reading header of HDU " + std::to_string(hdu));
    Metadata metadata = parseCards(header, nkeys);
    fits_free_memory(header, &status);

    return impl_->hdus[static_cast<std::size_t>(hdu)].compressed ? uncompressedImageHeader(metadata) : metadata;
}

namespace {

Metadata parseCards(const char* header, int nkeys) {
    Metadata metadata;
    for (int k = 0; k < nkeys; ++k) {
        char card[FLEN_CARD] = {};
        std::copy_n(header + static_cast<std::ptrdiff_t>(k) * 80, 80, card);

        char name[FLEN_KEYWORD] = {};
        int length = 0;
        int keyStatus = 0;
        fits_get_keyname(card, name, &length, &keyStatus);
        const std::string key = trim(name);
        if (key == "END") break;

        char value[FLEN_VALUE] = {};
        char comment[FLEN_COMMENT] = {};
        fits_parse_value(card, value, comment, &keyStatus);
        if (keyStatus != 0) {   // keep malformed cards visible rather than failing
            fits_clear_errmsg();
            metadata.append({key, {}, trim(card)});
            continue;
        }
        metadata.append({key, unquote(trim(value)), trim(comment)});
    }
    return metadata;
}

} // namespace

Metadata uncompressedImageHeader(const Metadata& table) {
    // FITS standard §10 (tiled image compression): the original image's
    // structural keywords are stored with a Z prefix; the binary table's own
    // structural and compression keywords are dropped. Keyword order in the
    // input does not matter.
    static const std::map<std::string, std::string, std::less<>> renamed{
        {"ZSIMPLE", "SIMPLE"}, {"ZTENSION", "XTENSION"}, {"ZBITPIX", "BITPIX"},  {"ZNAXIS", "NAXIS"},
        {"ZPCOUNT", "PCOUNT"}, {"ZGCOUNT", "GCOUNT"},    {"ZEXTEND", "EXTEND"},  {"ZBLOCKED", "BLOCKED"},
        {"ZHECKSUM", "CHECKSUM"}, {"ZDATASUM", "DATASUM"}, {"ZBLANK", "BLANK"}};
    static const std::set<std::string, std::less<>> tableOnly{
        "XTENSION", "BITPIX", "NAXIS",    "NAXIS1",   "NAXIS2",   "PCOUNT",   "GCOUNT",  "TFIELDS", "THEAP",
        "CHECKSUM", "DATASUM", "ZIMAGE",  "ZCMPTYPE", "ZQUANTIZ", "ZDITHER0", "ZMASKCMP", "ZTHEAP"};
    static const std::array<std::string_view, 11> tableIndexed{
        "TTYPE", "TFORM", "TUNIT", "TNULL", "TSCAL", "TZERO", "TDIM", "TDISP", "ZTILE", "ZNAME", "ZVAL"};

    auto indexedSuffix = [](std::string_view key, std::string_view prefix) -> std::string_view {
        if (key.size() <= prefix.size() || key.substr(0, prefix.size()) != prefix) return {};
        const std::string_view rest = key.substr(prefix.size());
        return std::all_of(rest.begin(), rest.end(), [](char c) { return c >= '0' && c <= '9'; }) ? rest
                                                                                                  : std::string_view{};
    };

    // Translate, keeping the original order.
    std::vector<MetadataRecord> records;
    for (const MetadataRecord& r : table.records()) {
        if (tableOnly.count(r.key)) continue;
        if (std::any_of(tableIndexed.begin(), tableIndexed.end(),
                        [&](std::string_view p) { return !indexedSuffix(r.key, p).empty(); }))
            continue;
        MetadataRecord out = r;
        if (auto it = renamed.find(r.key); it != renamed.end()) {
            out.key = it->second;
        } else if (auto n = indexedSuffix(r.key, "ZNAXIS"); !n.empty()) {
            out.key = "NAXIS" + std::string(n);
        }
        records.push_back(std::move(out));
    }

    // Mandatory keywords first, in the order the standard requires; the
    // rest follow in their original order.
    auto take = [&records](std::string_view key) -> std::optional<MetadataRecord> {
        auto it = std::find_if(records.begin(), records.end(), [&](const MetadataRecord& r) { return r.key == key; });
        if (it == records.end()) return std::nullopt;
        MetadataRecord r = std::move(*it);
        records.erase(it);
        return r;
    };

    Metadata result;
    const bool primary = std::any_of(records.begin(), records.end(),
                                     [](const MetadataRecord& r) { return r.key == "SIMPLE"; });
    if (primary) {
        result.append(*take("SIMPLE"));
    } else {
        result.append(take("XTENSION").value_or(MetadataRecord{"XTENSION", "IMAGE", "Image extension"}));
    }
    if (auto bitpix = take("BITPIX")) result.append(*bitpix);
    const auto naxis = take("NAXIS");
    if (naxis) result.append(*naxis);
    for (int i = 1; i <= 999; ++i) {
        auto axis = take("NAXIS" + std::to_string(i));
        if (!axis) break;
        result.append(*axis);
    }
    if (!primary) {
        result.append(take("PCOUNT").value_or(MetadataRecord{"PCOUNT", "0", "number of parameters"}));
        result.append(take("GCOUNT").value_or(MetadataRecord{"GCOUNT", "1", "number of groups"}));
    }
    for (MetadataRecord& r : records) result.append(std::move(r));
    return result;
}

std::shared_ptr<ImageDocument> FitsFile::readImage(int hdu) {
    const detail::LibraryGuard guard;
    const ImageFileEntry info = impl_->hdus.at(static_cast<std::size_t>(hdu));
    if (!info.hasImageData())
        throw FitsError("HDU " + std::to_string(hdu) + " of " + impl_->path + " has no image data", NOT_IMAGE);

    Metadata metadata = readHeader(hdu);   // also moves to the HDU
    const PixelMapping mapping = mappingFor(info.equivBitpix);

    dip::UnsignedArray sizes(info.axes.size());
    LONGLONG total = 1;
    for (std::size_t i = 0; i < info.axes.size(); ++i) {
        sizes[i] = static_cast<dip::uint>(info.axes[i]);
        total *= info.axes[i];
    }
    // FITS NAXIS1 varies fastest, as does DIPlib's first dimension with
    // normal strides, so CFITSIO can read straight into the image buffer.
    dip::Image image(sizes, 1, mapping.dipType);

    std::vector<LONGLONG> first(info.axes.size(), 1);
    int anyNull = 0;
    int status = 0;
    const float nanF = std::numeric_limits<float>::quiet_NaN();
    const double nanD = std::numeric_limits<double>::quiet_NaN();
    // Float output: undefined pixels become NaN. Integer output: raw values,
    // with BLANK reported through blankValue() below.
    void* nullValue = nullptr;
    if (mapping.fitsType == TFLOAT) nullValue = const_cast<float*>(&nanF);
    if (mapping.fitsType == TDOUBLE) nullValue = const_cast<double*>(&nanD);
    fits_read_pixll(impl_->fptr, mapping.fitsType, first.data(), total, nullValue, image.Origin(), &anyNull,
                    &status);
    check(status, "reading image data of HDU " + std::to_string(hdu));

    Provenance provenance{impl_->path, hdu, info.extName};
    auto doc = std::make_shared<ImageDocument>(std::move(image), std::move(metadata), std::move(provenance));

    if (!mapping.isFloat) {
        if (auto blank = doc->metadata().number("BLANK")) {
            const double bscale = doc->metadata().number("BSCALE").value_or(1.0);
            const double bzero = doc->metadata().number("BZERO").value_or(0.0);
            doc->setBlankValue(*blank * bscale + bzero);
        }
    }
    return doc;
}

bool FitsFile::canReadRegion(int hdu) const {
    return !impl_->unpackedWhole && hdu >= 0 && hdu < static_cast<int>(impl_->hdus.size()) &&
           impl_->hdus[static_cast<std::size_t>(hdu)].hasImageData();
}

void FitsFile::readRegion(int hdu, std::size_t plane, std::size_t x0, std::size_t y0, std::size_t w, std::size_t h,
                          std::size_t step, float* out) {
    const detail::LibraryGuard guard;
    const ImageFileEntry info = impl_->hdus.at(static_cast<std::size_t>(hdu));
    if (!info.hasImageData() || info.axes.size() < 2)
        throw FitsError("HDU " + std::to_string(hdu) + " of " + impl_->path + " has no image data", NOT_IMAGE);
    if (step == 0 || w == 0 || h == 0 || x0 + w > static_cast<std::size_t>(info.axes[0]) ||
        y0 + h > static_cast<std::size_t>(info.axes[1]))
        throw FitsError("region outside HDU " + std::to_string(hdu) + " of " + impl_->path, BAD_PIX_NUM);
    impl_->moveTo(hdu);
    const std::size_t naxis = info.axes.size();
    std::vector<long> first(naxis), last(naxis), inc(naxis, 1);
    first[0] = static_cast<long>(x0 + 1);
    last[0] = static_cast<long>(x0 + w);
    first[1] = static_cast<long>(y0 + 1);
    last[1] = static_cast<long>(y0 + h);
    inc[0] = inc[1] = static_cast<long>(step);
    std::size_t rest = plane;   // the higher axes, the first fastest
    for (std::size_t a = 2; a < naxis; ++a) {
        const auto n = static_cast<std::size_t>(info.axes[a]);
        first[a] = last[a] = static_cast<long>(rest % n + 1);
        rest /= n;
    }
    if (rest != 0) throw FitsError("no plane " + std::to_string(plane) + " in HDU " + std::to_string(hdu), BAD_PIX_NUM);
    float nan = std::numeric_limits<float>::quiet_NaN();
    int anyNull = 0;
    int status = 0;
    fits_read_subset(impl_->fptr, TFLOAT, first.data(), last.data(), inc.data(), &nan, out, &anyNull, &status);
    check(status, "reading part of HDU " + std::to_string(hdu));
    const std::size_t n = ((w + step - 1) / step) * ((h + step - 1) / step);
    for (std::size_t i = 0; i < n; ++i)
        if (!std::isfinite(out[i])) out[i] = nan;
}

std::shared_ptr<ImageDocument> loadFits(const std::string& path, int hdu) {
    FitsFile file = FitsFile::open(path);
    if (hdu < 0) hdu = file.defaultImageHdu();
    if (hdu < 0) throw FitsError(path + " contains no image data", NOT_IMAGE);
    return file.readImage(hdu);
}

} // namespace fv::io
