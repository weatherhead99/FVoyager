// Archon plugin: .acf parsing, tap lines, the frame layout and tap
// extraction (plugins/archon/ArchonConfig.h).

#include "testing.h"

#include "ArchonConfig.h"

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

using namespace fv::plugins::archon;

namespace {

// The keys that matter, written the way the Archon GUI and editors do:
// stray spaces, quotes, other sections (as deimos.acf).
const char* const kDeimos = R"([CONFIG]
    BIGBUF        = 0
SAMPLEMODE    = 1
FRAMEMODE=2
TAPLINE0="AM37L,1,100"
TAPLINE1="AM38R,1,100"
TAPLINE2="AM39L,1,100"
TAPLINE3="AM40R,1,100"
TAPLINE4="AM41L,1,100"
TAPLINE5="AM42R,1,100"
TAPLINE6="AM43L,1,100"
TAPLINE7="AM44R,1,100"
TAPLINE8="AM54L,1,100"
TAPLINE9="AM53R,1,100"
TAPLINE10="AM52L,1,100"
TAPLINE11="AM51R,1,100"
TAPLINE12="AM50L,1,100"
TAPLINE13="AM49R,1,100"
TAPLINE14="AM48L,1,100"
TAPLINE15="AM47R,1,100"
TAPLINES=16
LINECOUNT=4124
PIXELCOUNT=1094
LINE0=StartSeqSummitMode:
LINE1="STATE000; CALL InitialSetup"
[SYSTEM]
MOD1_TYPE=16
[MODE_FCS]
ACF:FRAMEMODE=0
ACF:TAPLINES=2
)";

void testParseAcf() {
    const AcfFile acf = parseAcf(kDeimos);
    FV_CHECK(acf.find("config", "bigbuf") && *acf.find("CONFIG", "BIGBUF") == "0");
    FV_CHECK(acf.find("CONFIG", "TAPLINE0") && *acf.find("CONFIG", "TAPLINE0") == "AM37L,1,100");
    FV_CHECK(acf.find("CONFIG", "LINE1") && *acf.find("CONFIG", "LINE1") == "STATE000; CALL InitialSetup");
    FV_CHECK(acf.find("SYSTEM", "MOD1_TYPE") && *acf.find("SYSTEM", "MOD1_TYPE") == "16");
    FV_CHECK(acf.find("MODE_FCS", "ACF:FRAMEMODE") && *acf.find("MODE_FCS", "ACF:FRAMEMODE") == "0");
    FV_CHECK(!acf.find("CONFIG", "ACF:FRAMEMODE"));   // the mode does not override [CONFIG]
    FV_CHECK(!acf.find("CONFIG", "NOPE") && !acf.find("NOPE", "TAPLINES"));

    // A pasted [CONFIG] body without its header, with comments and CRLF.
    const AcfFile pasted = parseAcf("; from the GUI\r\nTAPLINES=1\r\nTAPLINE0 = \"AD1L, 1.0, 100\"\r\n# done\r\n");
    FV_CHECK(pasted.find("CONFIG", "TAPLINE0") && *pasted.find("CONFIG", "TAPLINE0") == "AD1L, 1.0, 100");
}

void testTapLine() {
    Tap t = parseTapLine("AM38R,1,100");
    FV_CHECK(t.name == "AM38R" && t.adm && t.channel == 38 && t.rightToLeft && t.gain == 1.0 && t.offset == 100);
    t = parseTapLine(" AD1L, -2.5, 0 ");   // the manual's example has spaces
    FV_CHECK(t.name == "AD1L" && !t.adm && t.channel == 1 && !t.rightToLeft && t.gain == -2.5 && t.offset == 0);
    t = parseTapLine("ad16r");             // gain and offset left out
    FV_CHECK(t.channel == 16 && t.rightToLeft && t.gain == 1.0 && t.offset == 0);
    FV_CHECK_THROWS(parseTapLine("AD17L,1,0"), std::invalid_argument);   // ADC channels 1-16
    FV_CHECK_THROWS(parseTapLine("AM73L,1,0"), std::invalid_argument);   // ADM channels 1-72
    FV_CHECK_THROWS(parseTapLine("AM0L"), std::invalid_argument);
    FV_CHECK_THROWS(parseTapLine("AM5X,1,0"), std::invalid_argument);
    FV_CHECK_THROWS(parseTapLine("XX5L,1,0"), std::invalid_argument);
    FV_CHECK_THROWS(parseTapLine("AD2L,fast,0"), std::invalid_argument);
    FV_CHECK_THROWS(parseTapLine("AD2L,1,1.5"), std::invalid_argument);
    FV_CHECK_THROWS(parseTapLine("AD2L,1,0,9"), std::invalid_argument);
}

void testReadConfig() {
    const ArchonConfig c = readConfig(parseAcf(kDeimos));
    FV_CHECK(c.taps.size() == 16 && c.pixelCount == 1094 && c.lineCount == 4124);
    FV_CHECK(c.frameMode == FrameMode::Split && c.hdr);
    FV_CHECK(c.taps[8].name == "AM54L" && c.taps[15].channel == 47);

    // Defaults: FRAMEMODE 0, SAMPLEMODE 0.
    const ArchonConfig d = readConfig(parseAcf("TAPLINES=1\nTAPLINE0=\"AD1L,1,100\"\nPIXELCOUNT=10\nLINECOUNT=5\n"));
    FV_CHECK(d.frameMode == FrameMode::Top && !d.hdr && d.taps.size() == 1);

    FV_CHECK_THROWS(readConfig(parseAcf("PIXELCOUNT=10\nLINECOUNT=5\n")), std::invalid_argument);   // no TAPLINES
    FV_CHECK_THROWS(readConfig(parseAcf("TAPLINES=2\nTAPLINE0=AD1L\nPIXELCOUNT=10\nLINECOUNT=5\n")),
                    std::invalid_argument);                                                           // no TAPLINE1
    FV_CHECK_THROWS(readConfig(parseAcf("TAPLINES=1\nTAPLINE0=AD1L\nLINECOUNT=5\n")), std::invalid_argument);
    FV_CHECK_THROWS(readConfig(parseAcf("TAPLINES=1\nTAPLINE0=AD1L\nPIXELCOUNT=0\nLINECOUNT=5\n")),
                    std::invalid_argument);
    FV_CHECK_THROWS(readConfig(parseAcf("TAPLINES=1\nTAPLINE0=AD1L\nPIXELCOUNT=4\nLINECOUNT=5\nFRAMEMODE=3\n")),
                    std::invalid_argument);
    FV_CHECK_THROWS(readConfig(parseAcf("TAPLINES=1\nTAPLINE0=AD1L\nPIXELCOUNT=4\nLINECOUNT=5\nSAMPLEMODE=2\n")),
                    std::invalid_argument);
    try {
        readConfig(parseAcf("TAPLINES=1\nTAPLINE0=AD99L\nPIXELCOUNT=4\nLINECOUNT=5\n"));
        FV_CHECK(false);
    } catch (const std::invalid_argument& e) {
        FV_CHECK(std::string(e.what()).find("TAPLINE0") != std::string::npos);   // says which line
    }
}

void testFrameLayout() {
    const ArchonConfig c = readConfig(parseAcf(kDeimos));
    const FrameLayout l = frameLayout(c);
    FV_CHECK(l.width == 8 * 1094 && l.height == 2 * 4124 && l.blocks.size() == 16);
    // First half, taps 0-7, from FITS row 1 (the start of the Archon's
    // buffer, the top of the Archon GUI's window), filled from row 1 up:
    // AM37L at the bottom left in FITS. L taps start at the left, R at the right.
    FV_CHECK(l.blocks[0].x0 == 0 && l.blocks[0].y0 == 0 && !l.blocks[0].flipX && !l.blocks[0].flipY);
    FV_CHECK(l.blocks[1].x0 == 1094 && l.blocks[1].y0 == 0 && l.blocks[1].flipX && !l.blocks[1].flipY);
    FV_CHECK(l.blocks[7].x0 == 7 * 1094 && l.blocks[7].flipX);
    // Second half, taps 8-15, again from the left, filled from the last row down.
    FV_CHECK(l.blocks[8].x0 == 0 && l.blocks[8].y0 == 4124 && l.blocks[8].flipY && !l.blocks[8].flipX);
    FV_CHECK(l.blocks[15].x0 == 7 * 1094 && l.blocks[15].y0 == 4124 && l.blocks[15].flipY && l.blocks[15].flipX);

    FV_CHECK(checkFrame(c, l, 8752, 8248, 32).empty());
    FV_CHECK(checkFrame(c, l, 8752, 8250, 32).size() == 1);   // the example frame: another LINECOUNT
    FV_CHECK(checkFrame(c, l, 8752, 8248, 16).size() == 1);   // HDR config, 16-bit image

    // Top and bottom: one row.
    ArchonConfig t = c;
    t.frameMode = FrameMode::Top;
    t.hdr = false;
    FrameLayout lt = frameLayout(t);
    FV_CHECK(lt.width == 16 * 1094 && lt.height == 4124 && !lt.blocks[15].flipY && lt.blocks[15].x0 == 15 * 1094 &&
             lt.blocks[15].y0 == 0);
    FV_CHECK(checkFrame(t, lt, 16 * 1094, 4124, 16).empty());
    FV_CHECK(checkFrame(t, lt, 16 * 1094, 4124, 32).size() == 1);
    t.frameMode = FrameMode::Bottom;
    FV_CHECK(frameLayout(t).blocks[0].flipY && frameLayout(t).height == 4124);

    // Split with an odd count: the first row takes the extra tap.
    ArchonConfig odd = c;
    odd.taps.resize(3);
    const FrameLayout lo = frameLayout(odd);
    FV_CHECK(lo.width == 2 * 1094 && lo.height == 2 * 4124 && lo.blocks[1].y0 == 0 && lo.blocks[2].y0 == 4124 &&
             lo.blocks[2].x0 == 0);
    // One tap in split mode: a single row, filled from row 1 up.
    odd.taps.resize(1);
    FV_CHECK(frameLayout(odd).height == 4124 && frameLayout(odd).blocks[0].y0 == 0 && !frameLayout(odd).blocks[0].flipY);
}

void testPlacement() {
    TapBlock b;
    b.x0 = 10;
    b.y0 = 20;
    b.width = 4;
    b.height = 3;
    b.flipX = true;
    b.flipY = true;
    // As recorded: the first pixel read (0, 0) is at the block's top right.
    BlockPlacement p = placement(b, false);
    FV_CHECK(p.a == -1.0 && p.d == -1.0 && p.tx == 13.0 && p.ty == 22.0);
    // Readout order: unflipped, same block.
    p = placement(b, true);
    FV_CHECK(p.a == 1.0 && p.d == 1.0 && p.tx == 10.0 && p.ty == 20.0);
    b.flipX = b.flipY = false;
    p = placement(b, false);
    FV_CHECK(p.a == 1.0 && p.d == 1.0 && p.tx == 10.0 && p.ty == 20.0);
    // The Archon GUI's view of a 30-row frame: rows 20-22 become rows 9-7,
    // so the block's first line (FITS row 21) is at row 9, near the top.
    BlockPlacement g = flipFrameY(p, 30);
    FV_CHECK(g.a == 1.0 && g.d == -1.0 && g.tx == 10.0 && g.ty == 9.0);
    FV_CHECK(g.d * 2.0 + g.ty == 7.0);
    // Flipping twice gives the FITS view back.
    g = flipFrameY(g, 30);
    FV_CHECK(g.d == p.d && g.ty == p.ty);
}

void testExtract() {
    // A 2-tap split frame: 3 x 2 per tap. Tap 0 "AD1R" in rows 0-1, tap 1
    // "AD2L" in rows 2-3. Fill the frame by simulating the
    // Archon's writes: pixel k of line j of a tap holds 100 * tap + 10 * j + k.
    ArchonConfig c;
    c.taps = {parseTapLine("AD1R"), parseTapLine("AD2L")};
    c.pixelCount = 3;
    c.lineCount = 2;
    c.frameMode = FrameMode::Split;
    const FrameLayout l = frameLayout(c);
    FV_CHECK(l.width == 3 && l.height == 4);
    std::vector<std::uint16_t> frame(static_cast<std::size_t>(l.width * l.height), 0);
    for (const TapBlock& b : l.blocks)
        for (long long j = 0; j < b.height; ++j)
            for (long long k = 0; k < b.width; ++k) {
                const long long fx = b.x0 + (b.flipX ? b.width - 1 - k : k);
                const long long fy = b.y0 + (b.flipY ? b.height - 1 - j : j);
                frame[static_cast<std::size_t>(fy * l.width + fx)] = static_cast<std::uint16_t>(100 * static_cast<long long>(b.tap) + 10 * j + k);
            }
    // The frame as stored: tap 0 runs right to left in rows 0 (first
    // line) and 1; tap 1 left to right in rows 3 (first line) and 2.
    FV_CHECK(frame[0] == 2 && frame[2] == 0 && frame[3] == 12);
    FV_CHECK(frame[3 * 3 + 0] == 100 && frame[2 * 3 + 0] == 110);

    for (const TapBlock& b : l.blocks) {
        std::vector<std::uint16_t> out(static_cast<std::size_t>(b.width * b.height));
        extractBlock(frame.data(), 1, l.width, b, out.data(), [](std::uint16_t v) { return v; });
        bool ok = true;
        for (long long j = 0; j < b.height; ++j)
            for (long long k = 0; k < b.width; ++k)
                ok = ok && out[static_cast<std::size_t>(j * b.width + k)] == 100 * static_cast<long long>(b.tap) + 10 * j + k;
        FV_CHECK(ok);   // every tap comes out in readout order
        // ... and placement(..., false) puts each pixel back where it was.
        const BlockPlacement p = placement(b, false);
        bool back = true;
        for (long long j = 0; j < b.height; ++j)
            for (long long k = 0; k < b.width; ++k) {
                const auto fx = static_cast<long long>(p.a * double(k) + p.tx);
                const auto fy = static_cast<long long>(p.d * double(j) + p.ty);
                back = back && frame[static_cast<std::size_t>(fy * l.width + fx)] == out[static_cast<std::size_t>(j * b.width + k)];
            }
        FV_CHECK(back);
    }

    // HDR: the words become 16-bit units with their fraction.
    const std::vector<std::uint32_t> words{(133u << 16) | 0x8000u, (7u << 16), 0xFFFFFFFFu};
    TapBlock row;
    row.width = 3;
    row.height = 1;
    std::vector<float> hdr(3);
    extractBlock(words.data(), 1, 3, row, hdr.data(), [](std::uint32_t w) { return static_cast<float>(hdrValue(w)); });
    FV_CHECK(hdr[0] == 133.5f && hdr[1] == 7.0f);
    FV_CHECK_NEAR(hdrValue(0xFFFFFFFFu), 65535.0 + 65535.0 / 65536.0, 1e-12);
}

} // namespace

int main() {
    fv::test::run("acf parsing", testParseAcf);
    fv::test::run("tap lines", testTapLine);
    fv::test::run("configuration", testReadConfig);
    fv::test::run("frame layout", testFrameLayout);
    fv::test::run("tap placement", testPlacement);
    fv::test::run("tap extraction and HDR", testExtract);
    return fv::test::report();
}
