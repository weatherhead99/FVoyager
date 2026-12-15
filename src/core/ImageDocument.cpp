#include "fv/core/ImageDocument.h"

#include <diplib/math.h>

#include <filesystem>

namespace fv {

ImageDocument::ImageDocument(dip::Image image, Metadata metadata, Provenance provenance)
    : image_(std::move(image)), metadata_(std::move(metadata)), provenance_(std::move(provenance)) {
    updateDisplayImage();
}

void ImageDocument::setImage(dip::Image image) {
    image_ = std::move(image);
    updateDisplayImage();
    ++version_;
}

void ImageDocument::updateDisplayImage() {
    if (image_.IsForged() && image_.DataType().IsComplex()) {
        dip::Image modulus;
        dip::Abs(image_, modulus);
        display_ = modulus;
    } else {
        display_ = image_;   // shares the pixel buffer
    }
}

std::size_t ImageDocument::width() const {
    return image_.Dimensionality() >= 1 ? image_.Size(0) : 1;
}

std::size_t ImageDocument::height() const {
    return image_.Dimensionality() >= 2 ? image_.Size(1) : 1;
}

std::size_t ImageDocument::planeCount() const {
    std::size_t count = 1;
    for (dip::uint d = 2; d < image_.Dimensionality(); ++d) count *= image_.Size(d);
    return count;
}

std::string ImageDocument::displayName() const {
    std::string name = provenance_.path.empty()
                           ? std::string("untitled")
                           : std::filesystem::path(provenance_.path).filename().string();
    if (provenance_.hdu >= 0) name += "[" + std::to_string(provenance_.hdu) + "]";
    if (!provenance_.hduName.empty()) name += " " + provenance_.hduName;
    return name;
}

} // namespace fv
