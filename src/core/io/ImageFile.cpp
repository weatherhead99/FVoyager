#include "fv/core/io/ImageFile.h"

#include "fv/core/io/FitsFile.h"
#include "fv/core/io/NpyFile.h"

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

std::unique_ptr<ImageFile> openImageFile(const std::string& path) {
    if (NpyFile::isNpy(path)) return std::make_unique<NpyFile>(NpyFile::open(path));
    // FITS last: CFITSIO also opens gzip-compressed and remote files, so it
    // is the fallback rather than something to sniff for.
    return std::make_unique<FitsFile>(FitsFile::open(path));
}

} // namespace fv::io
