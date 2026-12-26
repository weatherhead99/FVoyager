#pragma once
// IRAF/NOAO-style image sections in FITS headers: DATASEC, BIASSEC,
// TRIMSEC, DETSEC, CCDSEC, AMPSEC, … with values like '[11:522,1:2002]'.

#include "fv/core/Metadata.h"
#include "fv/core/Region.h"
#include "fv/core/export.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace fv::io {

/// A parsed section: 1-based inclusive pixel ranges exactly as written.
/// x0 > x1 (or y0 > y1) means the axis is flipped, as in the DETSEC of
/// amplifiers read out in the opposite direction.
struct HeaderSection {
    long long x0 = 1, x1 = 1, y0 = 1, y1 = 1;
    bool flippedX() const { return x0 > x1; }
    bool flippedY() const { return y0 > y1; }
    friend bool operator==(const HeaderSection&, const HeaderSection&) = default;
};

/// Parses "[x0:x1,y0:y1]" (spaces allowed, values >= 1). nullopt otherwise.
FV_CORE_EXPORT std::optional<HeaderSection> parseHeaderSection(std::string_view text);

/// Region covering a section, in image data coordinates (FITS pixel 1 is
/// data pixel 0). Only meaningful for sections in this HDU's pixel frame.
FV_CORE_EXPORT Region sectionRegion(std::string name, const HeaderSection& section);

/// True for keywords whose section refers to this HDU's own pixels
/// (DATASEC, BIASSEC, TRIMSEC, …), false for other frames (DETSEC: the
/// detector/mosaic, CCDSEC: the CCD, AMPSEC: the amplifier).
FV_CORE_EXPORT bool isImageFrameSection(std::string_view keyword);

/// A *SEC keyword whose value looks like a section ("[…]") but is not a
/// standard one, so it cannot be drawn (e.g. numpy-style "[r0:r1:step,c0:c1:step]").
struct UnreadableSection {
    std::string keyword;
    std::string value;
    std::string reason;   ///< why it was not understood, e.g. "has a third (step) field"
    std::string layer;    ///< layer name in a mosaic; empty for one HDU
};

/// Why `text` is not a standard section, or empty if parseHeaderSection
/// accepts it.
FV_CORE_EXPORT std::string sectionProblem(std::string_view text);

/// *SEC keywords whose value starts with '[' but does not parse (first
/// occurrence of each keyword, as headerSectionRegions).
FV_CORE_EXPORT std::vector<UnreadableSection> unreadableHeaderSections(const Metadata& header);

/// One region per header keyword ending in "SEC" whose value parses as a
/// section (first occurrence wins). Each gets a fixed colour per keyword;
/// only image-frame sections are visible by default. source = "header".
FV_CORE_EXPORT std::vector<Region> headerSectionRegions(const Metadata& header);

} // namespace fv::io
