#pragma once
// Archon controller configurations (.acf files) and the frames they
// produce. Plain C++ (no Qt, no DIPlib), unit-tested in
// tests/test_archon.cpp.
//
// The Archon writes the pixels of each CCD output (tap) into one frame
// buffer, which the Archon GUI saves as a single FITS image without saying
// where the taps are. The [CONFIG] section says it (Archon manual,
// "Sampling and Deinterlacing"):
//   TAPLINES       the number of taps
//   TAPLINEn       "tap,gain,offset": tap is ADnd (ADC channel n, 1-16) or
//                  AMnd (ADM channel n, 1-72), d is L (the first pixel of
//                  each line goes at the left edge of the tap's part of the
//                  frame) or R (at its right edge)
//   PIXELCOUNT     pixels per line of each tap
//   LINECOUNT      lines of each tap
//   FRAMEMODE      0 top: the first line goes to the top of the frame
//                  buffer and the rest below it; 1 bottom: the first line
//                  goes to the bottom of the buffer; 2 split: the first
//                  half of the taps from the top, the second half from the
//                  bottom. The Archon GUI saves the buffer's top line as
//                  FITS row 1 (and draws it at the top of its window), so
//                  in FITS terms, and as FITS viewers show it, "top" is
//                  row 1, at the bottom: top mode runs up from row 1.
//   SAMPLEMODE     0: 16-bit pixels; 1: HDR, 32-bit words holding a 16-bit
//                  quotient and a 16-bit fraction (16.16 fixed point)
// Taps sit side by side in TAPLINE order, PIXELCOUNT wide each; in split
// mode the first half forms the row of blocks from FITS row 1 and the
// second half the row above it (archongui saveFITS writes the buffer from
// its start as row 1; on DEIMOS, TAPLINE0, AM37L, is at the top left in the
// Archon GUI, which is the bottom left in FITS). The [MODE_*] sections
// (camerad's) are read but not used: the Archon GUI always uses [CONFIG].

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace fv::plugins::archon {

/// An .acf file: INI sections of key = value. Section names and keys are
/// upper-cased; values lose surrounding whitespace and one pair of double
/// quotes. Lines before any section header count as [CONFIG], so the body
/// of [CONFIG] pasted on its own reads the same. ';' and '#' start comment
/// lines.
struct AcfFile {
    std::map<std::string, std::map<std::string, std::string>> sections;
    /// Null if missing; `section` and `key` are matched case-insensitively.
    const std::string* find(std::string_view section, std::string_view key) const;
};
AcfFile parseAcf(std::string_view text);

struct Tap {
    std::string name;            ///< as written, e.g. "AM37L"
    bool adm = false;            ///< an ADM channel ("AM"), else an ADC channel ("AD")
    int channel = 0;             ///< 1-16 (AD) or 1-72 (AM)
    bool rightToLeft = false;    ///< 'R': each line starts at the right edge of the tap's block
    double gain = 1.0;
    long long offset = 0;
};
/// Parses a TAPLINE value, "AM37L,1,100" (spaces allowed; gain and offset
/// may be left out). Throws std::invalid_argument.
Tap parseTapLine(std::string_view text);

enum class FrameMode { Top = 0, Bottom = 1, Split = 2 };

struct ArchonConfig {
    std::vector<Tap> taps;
    long long pixelCount = 0;
    long long lineCount = 0;
    FrameMode frameMode = FrameMode::Top;
    bool hdr = false;   ///< SAMPLEMODE 1
};
/// The taps and frame keys of the [CONFIG] section. Throws
/// std::invalid_argument saying which key is missing or wrong.
ArchonConfig readConfig(const AcfFile& acf);

/// Where one tap's pixels are in the frame, in FITS order (y = 0 is FITS
/// row 1, shown at the bottom).
struct TapBlock {
    std::size_t tap = 0;   ///< index into ArchonConfig::taps
    long long x0 = 0, y0 = 0;
    long long width = 0, height = 0;
    bool flipX = false;    ///< each line starts at the block's right edge
    bool flipY = false;    ///< the first line is the block's last FITS row (the Archon's bottom)
};

struct FrameLayout {
    long long width = 0, height = 0;
    std::vector<TapBlock> blocks;   ///< one per tap, in tap order
};
/// The frame a configuration produces. Split mode puts the first half of
/// the taps (rounded up) in the row of blocks from FITS row 1, filled from
/// row 1 up, and the rest in the row above, filled from the last row down.
FrameLayout frameLayout(const ArchonConfig& config);

/// Why a frame of width × height pixels of `bitsPerPixel` bits (16, 32;
/// 0 if neither) does not fit the configuration; empty if it does.
std::vector<std::string> checkFrame(const ArchonConfig& config, const FrameLayout& layout, long long width,
                                    long long height, int bitsPerPixel);

/// A tap's own image holds its pixels in readout order: (0, 0) is the first
/// pixel read, x runs along the line, y over the lines. This places it in
/// frame coordinates (x' = a x + tx, y' = d y + ty): where it was in the
/// frame, or with `readoutOrder` unflipped in the same block, so every tap
/// reads out from its block's lower-left corner.
struct BlockPlacement {
    double a = 1.0, d = 1.0, tx = 0.0, ty = 0.0;
};
BlockPlacement placement(const TapBlock& block, bool readoutOrder);
/// The same placement in the frame turned upside down (y' = frameHeight -
/// 1 - y): the Archon GUI's view, which draws the first line of its buffer
/// (FITS row 1) at the top, where FITS viewers (ds9, ginga, FVoyager) draw
/// row 1 at the bottom.
BlockPlacement flipFrameY(BlockPlacement p, long long frameHeight);

/// An HDR word in 16-bit units: the upper 16 bits are the quotient, the
/// lower 16 the remainder scaled to a 16-bit fraction.
inline double hdrValue(std::uint32_t word) { return static_cast<double>(word) / 65536.0; }

/// Copies one tap's block out of a frame into `out` (block.width ×
/// block.height, rows of block.width, in readout order). `frame` points at
/// pixel (0, 0); strides are in elements. `convert` maps In to Out.
template <typename In, typename Out, typename Convert>
void extractBlock(const In* frame, std::ptrdiff_t strideX, std::ptrdiff_t strideY, const TapBlock& block, Out* out,
                  Convert convert) {
    for (long long y = 0; y < block.height; ++y) {
        const long long fy = block.y0 + (block.flipY ? block.height - 1 - y : y);
        const In* row = frame + fy * strideY;
        Out* dst = out + y * block.width;
        for (long long x = 0; x < block.width; ++x) {
            const long long fx = block.x0 + (block.flipX ? block.width - 1 - x : x);
            dst[x] = convert(row[fx * strideX]);
        }
    }
}

} // namespace fv::plugins::archon
