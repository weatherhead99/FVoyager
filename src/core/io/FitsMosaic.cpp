#include "fv/core/io/FitsMosaic.h"

#include "fv/core/io/FitsSections.h"

#include <exception>
#include <optional>
#include <utility>

namespace fv::io {

std::vector<int> mosaicHdus(const ImageFile& file) {
    std::vector<int> hdus;
    for (const FitsHduInfo& info : file.hdus())
        if (info.hasImageData() && info.axes.size() >= 2) hdus.push_back(info.index);
    return hdus;
}

Frame loadFitsMosaic(ImageFile& file, const std::vector<std::shared_ptr<ILayoutProvider>>& providers) {
    Frame frame;
    for (int hdu : mosaicHdus(file)) {
        Layer layer;
        layer.document = file.readImage(hdu);
        const std::string& extName = file.hdus()[static_cast<std::size_t>(hdu)].extName;
        layer.name = extName.empty() ? "HDU " + std::to_string(hdu) : extName;
        layer.source = SourceRef{file.path(), hdu};
        frame.layers().push_back(std::move(layer));
    }

    // The primary header, for layouts that name detectors by its keywords.
    std::optional<Metadata> primary;
    if (!file.hdus().empty()) {
        try {
            primary = file.readHeader(file.hdus().front().index);
        } catch (const std::exception&) {
        }
    }

    std::vector<LayoutInput> inputs;
    inputs.reserve(frame.layers().size());
    for (const Layer& layer : frame.layers())
        inputs.push_back({&layer.document->metadata(), layer.width(), layer.height(), primary ? &*primary : nullptr});
    LayoutResult layout = autoLayout(inputs, providers);
    for (std::size_t i = 0; i < frame.layers().size() && i < layout.placements.size(); ++i) {
        frame.layers()[i].toFrame = layout.placements[i].toFrame;
        frame.layers()[i].crop = layout.placements[i].crop;
        frame.layers()[i].readout = layout.placements[i].readout;
    }
    frame.setLayoutName(std::move(layout.name));
    return frame;
}

std::vector<UnreadableSection> frameUnreadableSections(const Frame& frame) {
    std::vector<UnreadableSection> out;
    for (const Layer& layer : frame.layers()) {
        if (!layer.document) continue;
        for (UnreadableSection u : unreadableHeaderSections(layer.document->metadata())) {
            u.layer = frame.layers().size() > 1 ? layer.name : std::string();
            out.push_back(std::move(u));
        }
    }
    return out;
}

std::vector<Region> frameSectionRegions(const Frame& frame) {
    std::vector<Region> out;
    const bool detsecFrame = frame.layoutName() == "DETSEC";
    for (std::size_t i = 0; i < frame.layers().size(); ++i) {
        const Layer& layer = frame.layers()[i];
        if (!layer.document) continue;
        for (Region r : headerSectionRegions(layer.document->metadata())) {
            r.description = layer.name + "  " + r.description;
            r.layer = static_cast<int>(i);
            if (isImageFrameSection(r.name)) {
                out.push_back(transformed(std::move(r), layer.toFrame));
            } else if (r.name == "DETSEC" && detsecFrame) {
                r.style.dashed = false;   // this frame *is* the detector frame
                out.push_back(std::move(r));
            }
        }
    }
    return out;
}

} // namespace fv::io
