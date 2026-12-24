#include "fv/core/io/ImageFile.h"

#include <algorithm>
#include <cctype>

#include "fv/core/io/ArchonRawFile.h"
#include "fv/core/io/FitsFile.h"
#include "fv/core/io/Hdf5File.h"
#include "fv/core/io/NpyFile.h"

#include <filesystem>
#include <stdexcept>

namespace fv::io {

ImageFile::~ImageFile() = default;

int ImageFile::defaultImageHdu() const {
    int fallback = -1;
    for (const ImageFileEntry& info : hdus()) {
        if (!info.hasImageData()) continue;
        if (info.axes.size() >= 2) return info.index;
        if (fallback < 0) fallback = info.index;
    }
    return fallback;
}

int ImageFile::findHdu(const std::string& name) const {
    if (name.empty()) return -1;
    for (const ImageFileEntry& info : hdus())
        if (info.extName == name) return info.index;
    const auto lower = [](std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    const std::string wanted = lower(name);
    for (const ImageFileEntry& info : hdus())
        if (lower(info.extName) == wanted) return info.index;
    return -1;
}

int ImageFile::firstTableHdu() const {
    for (const ImageFileEntry& info : hdus())
        if (info.isTable()) return info.index;
    return -1;
}

std::unique_ptr<TableReader> ImageFile::openTable(int hdu) const {
    throw std::runtime_error(formatName() + " entry " + std::to_string(hdu) + " of " + path() + " is not a table");
}

bool ImageFile::canReadRegion(int /*hdu*/) const {
    return false;
}

void ImageFile::readRegion(int hdu, std::size_t, std::size_t, std::size_t, std::size_t, std::size_t, std::size_t,
                           float*) {
    throw std::runtime_error(formatName() + " entry " + std::to_string(hdu) + " of " + path() +
                             " cannot be read in parts");
}

std::unique_ptr<ImageFile> openImageFile(const std::string& path) {
    if (NpyFile::isNpy(path)) return std::make_unique<NpyFile>(NpyFile::open(path));
    if (Hdf5File::isHdf5(path)) return std::make_unique<Hdf5File>(Hdf5File::open(path));   // also MAT v7.3
    if (const std::string mat = matFileHeaderText(path); !mat.empty()) {
        throw Hdf5Error("This MAT-file uses MATLAB's older v5/v7 format, which is not HDF5 (\"" + mat +
                        "\"). FVoyager reads MAT-files saved in the -v7.3 format; in MATLAB: "
                        "save('file.mat', 'A', '-v7.3').");
    }
    // Archon GUI frames have no header, so the name decides: a .raw file is
    // one of them or nothing we read (open() says why).
    if (ArchonRawFile::hasRawExtension(path)) return std::make_unique<ArchonRawFile>(ArchonRawFile::open(path));
    // FITS last: CFITSIO also opens gzip-compressed and remote files, so it
    // is the fallback rather than something to sniff for.
    return std::make_unique<FitsFile>(FitsFile::open(path));
}

EntrySpec splitEntrySuffix(const std::string& text) {
    EntrySpec spec{text, std::nullopt, {}};
    if (text.size() < 3 || text.back() != ']') return spec;
    const std::size_t open = text.rfind('[');
    if (open == std::string::npos || open == 0) return spec;
    std::string inner = text.substr(open + 1, text.size() - open - 2);
    const auto blank = [](unsigned char c) { return std::isspace(c) != 0; };
    while (!inner.empty() && blank(static_cast<unsigned char>(inner.front()))) inner.erase(inner.begin());
    while (!inner.empty() && blank(static_cast<unsigned char>(inner.back()))) inner.pop_back();
    if (inner.size() >= 2 && (inner.front() == '\'' || inner.front() == '"') && inner.back() == inner.front())
        inner = inner.substr(1, inner.size() - 2);
    if (inner.empty()) return spec;
    spec.path = text.substr(0, open);
    if (std::all_of(inner.begin(), inner.end(), [](unsigned char c) { return std::isdigit(c) != 0; }) && inner.size() < 9)
        spec.hdu = std::stoi(inner);
    else
        spec.name = inner;
    return spec;
}

EntrySpec parseEntrySpec(const std::string& text) {
    std::error_code ec;
    if (std::filesystem::is_regular_file(std::filesystem::path(text), ec)) return {text, std::nullopt, {}};
    return splitEntrySuffix(text);
}

} // namespace fv::io
