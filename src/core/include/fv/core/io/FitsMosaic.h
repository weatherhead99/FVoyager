#pragma once
// Building mosaic frames from the image HDUs of one file or of several.

#include "fv/core/Frame.h"
#include "fv/core/Layout.h"
#include "fv/core/Region.h"
#include "fv/core/export.h"
#include "fv/core/io/FitsFile.h"
#include "fv/core/io/FitsSections.h"
#include "fv/core/io/ImageFile.h"

#include <memory>
#include <string>
#include <vector>

namespace fv::io {

/// HDUs that take part in a mosaic of this file: image HDUs with data and
/// at least two axes.
FV_CORE_EXPORT std::vector<int> mosaicHdus(const ImageFile& file);

/// Reads those HDUs as layers (named by EXTNAME, else "HDU n") and places
/// them with autoLayout (by default DETSEC, else a grid). Works for any
/// ImageFile; throws what its readImage throws.
FV_CORE_EXPORT Frame loadFitsMosaic(ImageFile& file,
                                    const std::vector<std::shared_ptr<ILayoutProvider>>& providers = {});

/// The same for the image HDUs of several files, placed together; each
/// HDU's layout sees its own file's primary header. With more than one
/// file, layer names start with the part of the file name that tells the
/// files apart ("5 AMPE" for DTU_DT-SCI_5_flat….fits among its siblings).
FV_CORE_EXPORT Frame loadFitsMosaic(const std::vector<ImageFile*>& files,
                                    const std::vector<std::shared_ptr<ILayoutProvider>>& providers = {});

/// A file's name without its folder, a compression suffix (.gz, .fz,
/// .bz2) and its format's extension (.fits, .fit, .fts, .h5, .hdf5, .mat,
/// .npy, .raw; case ignored): "flat_0.8.fits.fz" gives "flat_0.8".
FV_CORE_EXPORT std::string fileStem(const std::string& path);

/// What tells these file names apart: each name without the prefix and
/// suffix they all share (cut back to a break between words, so "1" and
/// "10" stay whole), and without .fits, .fz, .gz and the like. One name, or
/// names that are all the same: empty strings.
FV_CORE_EXPORT std::vector<std::string> distinctNameParts(const std::vector<std::string>& fileNames);

/// Header section regions of every layer, in frame coordinates. Sections in
/// a layer's own pixels (DATASEC, BIASSEC, …) go through its placement;
/// DETSEC is already in frame coordinates when the DETSEC layout placed the
/// frame; other frames (CCDSEC, AMPSEC) are left out. Descriptions are
/// prefixed with the layer name; `layer` is set to the layer's index.
FV_CORE_EXPORT std::vector<Region> frameSectionRegions(const Frame& frame);

/// One rectangle round the pixels shown of each visible layer of a mosaic
/// (none for a frame of one layer), in frame coordinates as the frame
/// places them now (turns and trims included), named kLayerOutlinesName
/// and labelled with the layer's label (Layer::label), else its name; the
/// label is centred. Hidden until shown from the Regions panel.
FV_CORE_EXPORT std::vector<Region> layerOutlineRegions(const Frame& frame);

/// unreadableHeaderSections of every layer, with the layer name set.
FV_CORE_EXPORT std::vector<UnreadableSection> frameUnreadableSections(const Frame& frame);

} // namespace fv::io
