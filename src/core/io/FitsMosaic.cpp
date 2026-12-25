#include "fv/core/io/FitsMosaic.h"

#include "fv/core/io/FitsSections.h"

#include <algorithm>
#include <thread>
#include <mutex>
#include <atomic>
#include <cctype>
#include <exception>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace fv::io {

std::vector<int> mosaicHdus(const ImageFile& file) {
    std::vector<int> hdus;
    for (const FitsHduInfo& info : file.hdus())
        if (info.hasImageData() && info.axes.size() >= 2) hdus.push_back(info.index);
    return hdus;
}

Frame loadFitsMosaic(ImageFile& file, const std::vector<std::shared_ptr<ILayoutProvider>>& providers) {
    return loadFitsMosaic(std::vector<ImageFile*>{&file}, providers);
}

std::string fileStem(const std::string& path) {
    std::string n = std::filesystem::path(path).filename().string();
    const auto lower = [](std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    // A compression suffix, then the format's own (case ignored).
    static const std::vector<std::vector<std::string>> groups{
        {".gz", ".fz", ".bz2"}, {".fits", ".fit", ".fts", ".h5", ".hdf5", ".mat", ".npy", ".raw"}};
    for (const std::vector<std::string>& group : groups)
        for (const std::string& ext : group) {
            const std::string& e = ext;
            if (n.size() > e.size() && lower(n.substr(n.size() - e.size())) == e) {
                n.erase(n.size() - e.size());
                break;
            }
        }
    return n;
}

std::vector<std::string> distinctNameParts(const std::vector<std::string>& fileNames) {
    std::vector<std::string> names;
    for (const std::string& path : fileNames) names.push_back(fileStem(path));
    std::vector<std::string> out(names.size());
    if (names.size() < 2) return out;
    const auto word = [](char c) { return std::isalnum(static_cast<unsigned char>(c)) != 0; };
    std::size_t shortest = names.front().size();
    for (const std::string& n : names) shortest = std::min(shortest, n.size());
    std::size_t prefix = 0;
    while (prefix < shortest &&
           std::all_of(names.begin(), names.end(), [&](const std::string& n) { return n[prefix] == names[0][prefix]; }))
        ++prefix;
    // Cut back to a break between words, unless a name ends there.
    while (prefix > 0 && word(names[0][prefix - 1]) &&
           std::any_of(names.begin(), names.end(), [&](const std::string& n) { return n.size() > prefix && word(n[prefix]); }))
        --prefix;
    std::size_t suffix = 0;
    while (suffix < shortest - prefix &&
           std::all_of(names.begin(), names.end(), [&](const std::string& n) {
               return n[n.size() - 1 - suffix] == names[0][names[0].size() - 1 - suffix];
           }))
        ++suffix;
    while (suffix > 0 && word(names[0][names[0].size() - suffix]) &&
           std::any_of(names.begin(), names.end(), [&](const std::string& n) {
               return n.size() > prefix + suffix && word(n[n.size() - 1 - suffix]);
           }))
        --suffix;
    for (std::size_t k = 0; k < names.size(); ++k) out[k] = names[k].substr(prefix, names[k].size() - prefix - suffix);
    return out;
}

Frame loadFitsMosaic(const std::vector<ImageFile*>& files, const std::vector<std::shared_ptr<ILayoutProvider>>& providers) {
    std::vector<std::string> paths;
    for (const ImageFile* file : files) paths.push_back(file->path());
    const std::vector<std::string> tags = distinctNameParts(paths);

    Frame frame;
    // The primary header of each file, for layouts that name detectors by its keywords.
    std::vector<std::optional<Metadata>> primaries(files.size());
    std::vector<std::size_t> fileOf;
    for (std::size_t f = 0; f < files.size(); ++f) {
        ImageFile& file = *files[f];
        if (!file.hdus().empty()) {
            try {
                primaries[f] = file.readHeader(file.hdus().front().index);
            } catch (const std::exception&) {
            }
        }
        for (int hdu : mosaicHdus(file)) {
            Layer layer;
            layer.document = file.readImage(hdu);
            const std::string& extName = file.hdus()[static_cast<std::size_t>(hdu)].extName;
            layer.name = extName.empty() ? "HDU " + std::to_string(hdu) : extName;
            if (files.size() > 1) layer.name = (tags[f].empty() ? std::to_string(f + 1) : tags[f]) + " " + layer.name;
            layer.source = SourceRef{file.path(), hdu};
            frame.layers().push_back(std::move(layer));
            fileOf.push_back(f);
        }
    }

    std::vector<LayoutInput> inputs;
    inputs.reserve(frame.layers().size());
    for (std::size_t i = 0; i < frame.layers().size(); ++i) {
        const Layer& layer = frame.layers()[i];
        const std::optional<Metadata>& primary = primaries[fileOf[i]];
        inputs.push_back({&layer.document->metadata(), layer.width(), layer.height(), primary ? &*primary : nullptr});
    }
    LayoutResult layout = autoLayout(inputs, providers);
    for (std::size_t i = 0; i < frame.layers().size() && i < layout.placements.size(); ++i) {
        frame.layers()[i].toFrame = layout.placements[i].toFrame;
        frame.layers()[i].crop = layout.placements[i].crop;
        frame.layers()[i].readout = layout.placements[i].readout;
    }
    frame.setLayoutName(std::move(layout.name));
    return frame;
}

std::optional<Frame> planFitsMosaic(const std::vector<ImageFile*>& files,
                                    const std::vector<std::shared_ptr<ILayoutProvider>>& providers, bool anyFormat) {
    if (!anyFormat)
        for (const ImageFile* file : files)
            if (file->formatName() != "FITS") return std::nullopt;
    std::vector<std::string> paths;
    for (const ImageFile* file : files) paths.push_back(file->path());
    const std::vector<std::string> tags = distinctNameParts(paths);

    Frame frame;
    std::vector<std::optional<Metadata>> primaries(files.size());
    std::vector<std::size_t> fileOf;
    for (std::size_t f = 0; f < files.size(); ++f) {
        ImageFile& file = *files[f];
        if (!file.hdus().empty()) {
            try {
                primaries[f] = file.readHeader(file.hdus().front().index);
            } catch (const std::exception&) {
            }
        }
        for (int hdu : mosaicHdus(file)) {
            const ImageFileEntry& entry = file.hdus()[static_cast<std::size_t>(hdu)];
            if (entry.axes.size() < 2) return std::nullopt;
            std::size_t planes = 1;
            for (std::size_t a = 2; a < entry.axes.size(); ++a) planes *= static_cast<std::size_t>(entry.axes[a]);
            Layer layer;
            layer.name = entry.extName.empty() ? "HDU " + std::to_string(hdu) : entry.extName;
            if (files.size() > 1) layer.name = (tags[f].empty() ? std::to_string(f + 1) : tags[f]) + " " + layer.name;
            layer.source = SourceRef{file.path(), hdu};
            layer.remote = std::make_shared<PendingPixels>(
                static_cast<std::size_t>(entry.axes[0]), static_cast<std::size_t>(entry.axes[1]), planes,
                file.readHeader(hdu), layer.source.displayName());
            frame.layers().push_back(std::move(layer));
            fileOf.push_back(f);
        }
    }
    std::vector<LayoutInput> inputs;
    inputs.reserve(frame.layers().size());
    for (std::size_t i = 0; i < frame.layers().size(); ++i) {
        const Layer& layer = frame.layers()[i];
        const std::optional<Metadata>& primary = primaries[fileOf[i]];
        inputs.push_back({&layer.metadata(), layer.width(), layer.height(), primary ? &*primary : nullptr});
    }
    LayoutResult layout = autoLayout(inputs, providers);
    for (std::size_t i = 0; i < frame.layers().size() && i < layout.placements.size(); ++i) {
        frame.layers()[i].toFrame = layout.placements[i].toFrame;
        frame.layers()[i].crop = layout.placements[i].crop;
        frame.layers()[i].readout = layout.placements[i].readout;
    }
    frame.setLayoutName(std::move(layout.name));
    return frame;
}

void readPlannedLayers(const Frame& planned, const std::vector<ImageFile*>& files,
                       const std::function<void(std::size_t, std::shared_ptr<ImageDocument>)>& onRead,
                       const std::function<bool()>& cancelled, std::size_t threads) {
    // The layers of each file, read in order by one thread per file (a
    // file's handle is not shared between threads).
    std::vector<std::vector<std::size_t>> byFile(files.size());
    for (std::size_t i = 0; i < planned.layers().size(); ++i) {
        const Layer& layer = planned.layers()[i];
        if (!layer.pending()) continue;   // has its pixels, or reads them in parts
        for (std::size_t f = 0; f < files.size(); ++f)
            if (files[f]->path() == layer.source.path) {
                byFile[f].push_back(i);
                break;
            }
    }
    std::atomic<std::size_t> nextFile{0};
    std::mutex errorMutex;
    std::exception_ptr error;
    std::atomic<bool> failed{false};
    auto worker = [&] {
        for (std::size_t f; (f = nextFile++) < files.size();) {
            for (std::size_t i : byFile[f]) {
                if ((cancelled && cancelled()) || failed) return;
                try {
                    const Layer& layer = planned.layers()[i];
                    std::shared_ptr<ImageDocument> read = files[f]->readImage(layer.source.hdu);
                    // Placed by the listed size: a layer read otherwise would be misplaced.
                    if (read->width() != layer.width() || read->height() != layer.height())
                        throw std::runtime_error(layer.source.displayName() + " is " +
                                                 std::to_string(read->width()) + " x " +
                                                 std::to_string(read->height()) + " pixels, not the " +
                                                 std::to_string(layer.width()) + " x " +
                                                 std::to_string(layer.height()) + " its listing gives");
                    onRead(i, std::move(read));
                } catch (...) {
                    const std::lock_guard<std::mutex> lock(errorMutex);
                    if (!error) error = std::current_exception();
                    failed = true;
                    return;
                }
            }
        }
    };
    const std::size_t n = std::max<std::size_t>(1, std::min(threads, files.size()));
    std::vector<std::thread> pool;
    for (std::size_t t = 1; t < n; ++t) pool.emplace_back(worker);
    worker();
    for (std::thread& t : pool) t.join();
    if (error) std::rethrow_exception(error);
}

std::vector<UnreadableSection> frameUnreadableSections(const Frame& frame) {
    std::vector<UnreadableSection> out;
    for (const Layer& layer : frame.layers()) {
        if (!layer.document) continue;
        for (UnreadableSection u : unreadableHeaderSections(layer.document->metadata())) {
            if (layer.ignoresSection(u.keyword)) continue;
            u.layer = frame.layers().size() > 1 ? layer.name : std::string();
            out.push_back(std::move(u));
        }
    }
    return out;
}

std::vector<Region> layerSectionRegions(const Layer& layer) {
    std::vector<Region> out = headerSectionRegions(layer.metadata());
    std::erase_if(out, [&](const Region& r) { return layer.ignoresSection(r.name); });
    return out;
}

std::vector<Region> frameSectionRegions(const Frame& frame) {
    std::vector<Region> out;
    const bool detsecFrame = frame.layoutName() == "DETSEC";
    for (std::size_t i = 0; i < frame.layers().size(); ++i) {
        const Layer& layer = frame.layers()[i];
        if (!layer.document && !layer.pending()) continue;   // a layer still being read has its header
        for (Region r : layerSectionRegions(layer)) {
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

std::vector<Region> layerOutlineRegions(const Frame& frame) {
    std::vector<Region> out;
    if (frame.layers().size() < 2) return out;
    for (std::size_t i = 0; i < frame.layers().size(); ++i) {
        const Layer& layer = frame.layers()[i];
        if (!layer.visible || !layer.hasPixels()) continue;
        const PixelRect px = layer.shownPixels();
        if (px.empty()) continue;
        Region r = transformed(Region::pixelRect(kLayerOutlinesName, px.x0, px.x1, px.y0, px.y1), layer.toFrame);
        r.source = kLayerOutlinesSource;
        r.description = layer.name;
        r.layer = static_cast<int>(i);
        r.label = layer.label.empty() ? layer.name : layer.label;
        r.centreLabel = true;
        r.style.color = Rgba{255, 210, 0, 255};   // apart from the header sections' green
        r.visible = false;
        out.push_back(std::move(r));
    }
    return out;
}

} // namespace fv::io
