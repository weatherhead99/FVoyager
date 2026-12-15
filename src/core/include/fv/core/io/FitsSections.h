#pragma once
// IRAF/NOAO-style image sections in FITS headers: DATASEC, BIASSEC,
// TRIMSEC, DETSEC, CCDSEC, AMPSEC, … with values like '[11:522,1:2002]'.

#include "fv/core/Metadata.h"
#include "fv/core/Region.h"
#include "fv/core/export.h"

#include <optional>
#include <string_view>
#include <vector>

namespace fv::io {

/// A parsed section: 1-based inclusive pixel ranges exactly as written.
/// x0 > x1 (or y0 > y1) means the axis is flipped, as in the DETSEC of
/// amplifiers read out in the opposite direction.
struct FitsSection {
    long long x0 = 1, x1 = 1, y0 = 1, y1 = 1;
    bool flippedX() const { return x0 > x1; }
    bool flippedY() const { return y0 > y1; }
    friend bool operator==(const FitsSection&, const FitsSection&) = default;
};

/// Parses "[x0:x1,y0:y1]" (spaces allowed, values >= 1). nullopt otherwise.
FV_CORE_EXPORT std::optional<FitsSection> parseFitsSection(std::string_view text);

/// Region covering a section, in image data coordinates (FITS pixel 1 is
/// data pixel 0). Only meaningful for sections in this HDU's pixel frame.
FV_CORE_EXPORT Region sectionRegion(std::string name, const FitsSection& section);

/// True for keywords whose section refers to this HDU's own pixels
/// (DATASEC, BIASSEC, TRIMSEC, …), false for other frames (DETSEC: the
/// detector/mosaic, CCDSEC: the CCD, AMPSEC: the amplifier).
FV_CORE_EXPORT bool isImageFrameSection(std::string_view keyword);

/// One region per header keyword ending in "SEC" whose value parses as a
/// section (first occurrence wins). Each gets a fixed colour per keyword;
/// only image-frame sections are visible by default. source = "header".
FV_CORE_EXPORT std::vector<Region> headerSectionRegions(const Metadata& header);

} // namespace fv::io
