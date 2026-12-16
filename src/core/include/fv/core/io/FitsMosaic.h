#pragma once
// Building mosaic frames from FITS files (milestone 3: the image HDUs of
// one file; multi-file grouping follows in milestone 5).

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

/// Header section regions of every layer, in frame coordinates. Sections in
/// a layer's own pixels (DATASEC, BIASSEC, …) go through its placement;
/// DETSEC is already in frame coordinates when the DETSEC layout placed the
/// frame; other frames (CCDSEC, AMPSEC) are left out. Descriptions are
/// prefixed with the layer name; `layer` is set to the layer's index.
FV_CORE_EXPORT std::vector<Region> frameSectionRegions(const Frame& frame);

/// unreadableHeaderSections of every layer, with the layer name set.
FV_CORE_EXPORT std::vector<UnreadableSection> frameUnreadableSections(const Frame& frame);

} // namespace fv::io
