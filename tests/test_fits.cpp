// FITS reading: type mapping, scaling, BLANK, cubes, extensions, headers,
// tile compression. Test files are written with CFITSIO into a temp folder.

#include "testing.h"

#include "fv/core/ImagePlane.h"
#include "fv/core/Display.h"
#include "fv/core/io/FitsFile.h"
#include "fv/core/io/HeaderSections.h"

#include <fitsio.h>

#include <cmath>
#include <filesystem>
#include <limits>
#include <random>
#include <vector>

namespace fs = std::filesystem;
using namespace fv;
using fv::io::FitsError;
using fv::io::FitsFile;
using fv::io::EntryKind;

namespace {

fs::path tempDir() {
    static const fs::path dir = [] {
        std::random_device rd;
        fs::path d = fs::temp_directory_path() / ("fvoyager-test-" + std::to_string(rd()));
        fs::create_directories(d);
        return d;
    }();
    return dir;
}

/// RAII CFITSIO writer for building test files; "!" overwrites.
struct Writer {
    fitsfile* f = nullptr;
    int status = 0;
    explicit Writer(const fs::path& path) {
        fits_create_file(&f, ("!" + path.string()).c_str(), &status);
    }
    ~Writer() {
        int s = 0;
        if (f) fits_close_file(f, &s);
    }
    void image(int bitpix, std::vector<long> axes) {
        fits_create_img(f, bitpix, static_cast<int>(axes.size()), axes.data(), &status);
    }
    template <typename T>
    void pixels(int datatype, std::vector<T> values) {
        fits_write_img(f, datatype, 1, static_cast<LONGLONG>(values.size()), values.data(), &status);
    }
    void key(const char* name, double v) { fits_update_key(f, TDOUBLE, name, &v, nullptr, &status); }
    void key(const char* name, long v) { fits_update_key(f, TLONG, name, &v, nullptr, &status); }
    void key(const char* name, const char* v) {
        fits_update_key(f, TSTRING, name, const_cast<char*>(v), nullptr, &status);
    }
};

void testUnsigned16() {
    const fs::path path = tempDir() / "u16.fits";
    {
        Writer w(path);
        w.image(USHORT_IMG, {3, 2});   // stored as BITPIX 16 + BZERO 32768
        w.pixels<unsigned short>(TUSHORT, {0, 1, 2, 30000, 65534, 65535});
        FV_CHECK(w.status == 0);
    }
    FitsFile file = FitsFile::open(path.string());
    FV_CHECK(file.hdus().size() == 1);
    FV_CHECK(file.hdus()[0].equivBitpix == USHORT_IMG);
    FV_CHECK(file.hdus()[0].describe().find("uint16") != std::string::npos);

    auto doc = file.readImage(0);
    FV_CHECK(doc->image().DataType() == dip::DT_UINT16);
    FV_CHECK(doc->width() == 3 && doc->height() == 2 && doc->planeCount() == 1);
    FV_CHECK(doc->metadata().number("BZERO") == 32768.0);
    const PlaneView view = planeView(*doc);
    FV_CHECK(sampleAt(view, 1, 0) == 1.0);
    FV_CHECK(sampleAt(view, 0, 1) == 30000.0);
    FV_CHECK(sampleAt(view, 2, 1) == 65535.0);
    FV_CHECK(!sampleAt(view, 3, 0).has_value());   // out of range
}

void testFloatCubeWithNaN() {
    const fs::path path = tempDir() / "cube.fits";
    std::vector<float> values(4 * 3 * 2);
    for (std::size_t i = 0; i < values.size(); ++i) values[i] = static_cast<float>(i) * 1.5f;
    values[5] = std::numeric_limits<float>::quiet_NaN();   // plane 0, x=1, y=1
    {
        Writer w(path);
        w.image(FLOAT_IMG, {4, 3, 2});
        w.pixels<float>(TFLOAT, values);
        FV_CHECK(w.status == 0);
    }
    auto doc = io::loadFits(path.string());
    FV_CHECK(doc->image().DataType() == dip::DT_SFLOAT);
    FV_CHECK(doc->width() == 4 && doc->height() == 3 && doc->planeCount() == 2);

    const PlaneView plane0 = planeView(*doc, 0);
    FV_CHECK(!sampleAt(plane0, 1, 1).has_value());
    FV_CHECK(planeStats(plane0).validCount == 11);

    const PlaneView plane1 = planeView(*doc, 1);
    FV_CHECK(sampleAt(plane1, 0, 0) == 18.0);   // index 12
    FV_CHECK(sampleAt(plane1, 3, 2) == 34.5);   // index 23
    FV_CHECK_THROWS(planeView(*doc, 2), std::out_of_range);
}

void testBlank() {
    const fs::path path = tempDir() / "blank.fits";
    {
        Writer w(path);
        w.image(SHORT_IMG, {4});
        w.key("BLANK", -999L);
        w.pixels<short>(TSHORT, {-999, 5, 7, 9});
        FV_CHECK(w.status == 0);
    }
    auto doc = io::loadFits(path.string());
    FV_CHECK(doc->image().DataType() == dip::DT_SINT16);
    FV_CHECK(doc->blankValue() == -999.0);
    FV_CHECK(doc->height() == 1);
    const PlaneView view = planeView(*doc);
    FV_CHECK(!sampleAt(view, 0, 0).has_value());
    const Levels levels = autoLevels(view, AutoLevelMode::MinMax);
    FV_CHECK(levels.low == 5.0 && levels.high == 9.0);
}

void testScaledIntegerBecomesFloat() {
    const fs::path path = tempDir() / "scaled.fits";
    {
        Writer w(path);
        w.image(SHORT_IMG, {4});
        w.key("BSCALE", 0.5);
        w.key("BZERO", 10.0);
        fits_set_bscale(w.f, 1.0, 0.0, &w.status);   // write raw stored values
        w.pixels<short>(TSHORT, {0, 2, 4, 6});
        FV_CHECK(w.status == 0);
    }
    auto doc = io::loadFits(path.string());
    FV_CHECK(doc->image().DataType() == dip::DT_SFLOAT);
    const PlaneView view = planeView(*doc);
    FV_CHECK(sampleAt(view, 0, 0) == 10.0);
    FV_CHECK(sampleAt(view, 3, 0) == 13.0);
}

void testExtensionsAndHeader() {
    const fs::path path = tempDir() / "mef.fits";
    {
        Writer w(path);
        w.image(BYTE_IMG, {});   // empty primary HDU
        w.image(LONG_IMG, {5, 4});
        w.key("EXTNAME", "SCI");
        w.key("OBJECT", "M31 'core'");
        w.key("EXPTIME", 30.0);
        fits_write_comment(w.f, "written by test_fits", &w.status);
        std::vector<int> px(20);
        for (int i = 0; i < 20; ++i) px[static_cast<std::size_t>(i)] = i - 10;
        w.pixels<int>(TINT, px);
        char* ttype[] = {const_cast<char*>("FLUX")};
        char* tform[] = {const_cast<char*>("1E")};
        fits_create_tbl(w.f, BINARY_TBL, 0, 1, ttype, tform, nullptr, "CAT", &w.status);
        FV_CHECK(w.status == 0);
    }
    FitsFile file = FitsFile::open(path.string());
    FV_CHECK(file.hdus().size() == 3);
    FV_CHECK(!file.hdus()[0].hasImageData());
    FV_CHECK(file.hdus()[1].extName == "SCI");
    FV_CHECK(file.hdus()[2].kind == EntryKind::BinaryTable);
    FV_CHECK(file.hdus()[2].extName == "CAT");
    FV_CHECK(file.defaultImageHdu() == 1);
    FV_CHECK_THROWS(file.readImage(2), FitsError);
    FV_CHECK_THROWS(file.readImage(7), std::out_of_range);

    auto doc = file.readImage(1);
    FV_CHECK(doc->image().DataType() == dip::DT_SINT32);
    FV_CHECK(doc->provenance().hdu == 1 && doc->provenance().hduName == "SCI");
    FV_CHECK(doc->displayName() == "mef.fits[1] SCI");
    FV_CHECK(doc->metadata().value("OBJECT") == std::string("M31 'core'"));
    FV_CHECK(doc->metadata().number("EXPTIME") == 30.0);
    bool sawComment = false;
    for (const auto& r : doc->metadata().records())
        if (r.key == "COMMENT" && r.comment.find("written by test_fits") != std::string::npos) sawComment = true;
    FV_CHECK(sawComment);
    FV_CHECK(sampleAt(planeView(*doc), 0, 0) == -10.0);
}

void testTileCompressed() {
    const fs::path path = tempDir() / "rice.fits";
    std::vector<short> px(64 * 48);
    for (std::size_t i = 0; i < px.size(); ++i) px[i] = static_cast<short>(i % 1000);
    {
        Writer w(path);
        fits_set_compression_type(w.f, RICE_1, &w.status);
        w.image(SHORT_IMG, {64, 48});
        w.pixels<short>(TSHORT, px);
        FV_CHECK(w.status == 0);
    }
    FitsFile file = FitsFile::open(path.string());
    const int hdu = file.defaultImageHdu();
    FV_CHECK(hdu == 1);
    FV_CHECK(file.hdus()[1].compressed);
    FV_CHECK(file.hdus()[1].axes == (std::vector<long long>{64, 48}));

    // Header must be the uncompressed-image view, not the binary table.
    Metadata header = file.readHeader(1);
    // CFITSIO compresses a would-be primary image into HDU 1 and records ZSIMPLE,
    // so the reconstructed header is a primary one.
    FV_CHECK(header.records().at(0).key == "SIMPLE");
    FV_CHECK(header.find("PCOUNT") == nullptr);
    FV_CHECK(header.records().at(1).key == "BITPIX" && header.number("BITPIX") == 16.0);
    FV_CHECK(header.number("NAXIS") == 2.0);
    FV_CHECK(header.number("NAXIS1") == 64.0);
    FV_CHECK(header.number("NAXIS2") == 48.0);
    FV_CHECK(header.find("ZBITPIX") == nullptr);
    FV_CHECK(header.find("ZIMAGE") == nullptr);
    FV_CHECK(header.find("TFORM1") == nullptr);
    FV_CHECK(header.find("ZTILE1") == nullptr);

    auto doc = file.readImage(1);
    const PlaneView view = planeView(*doc);
    FV_CHECK(sampleAt(view, 0, 0) == 0.0);
    FV_CHECK(sampleAt(view, 63, 47) == static_cast<double>((64 * 48 - 1) % 1000));
}

// Binary-table header laid out like an LSST test-stand amplifier segment:
// BSCALE/BZERO before ZIMAGE, duplicate EXTNAME, both checksum pairs.
// CFITSIO's fits_convert_hdr2str fails on exactly this layout.
void testCompressedHeaderTranslation() {
    Metadata table;
    for (const MetadataRecord& r : std::vector<MetadataRecord>{
             {"XTENSION", "BINTABLE", ""}, {"BITPIX", "8", ""},          {"NAXIS", "2", ""},
             {"NAXIS1", "8", ""},          {"NAXIS2", "2080", ""},       {"PCOUNT", "956646", ""},
             {"GCOUNT", "1", ""},          {"TFIELDS", "1", ""},         {"BSCALE", "1", ""},
             {"BZERO", "32768", ""},       {"TTYPE1", "COMPRESSED_DATA", ""}, {"TFORM1", "1PB(483)", ""},
             {"ZIMAGE", "T", ""},          {"ZTENSION", "IMAGE", ""},    {"ZBITPIX", "16", ""},
             {"ZNAXIS", "2", ""},          {"ZNAXIS1", "550", ""},       {"ZNAXIS2", "2080", ""},
             {"ZPCOUNT", "0", ""},         {"ZGCOUNT", "1", ""},         {"ZTILE1", "550", ""},
             {"ZTILE2", "1", ""},          {"ZCMPTYPE", "RICE_1", ""},   {"ZNAME1", "BLOCKSIZE", ""},
             {"ZVAL1", "32", ""},          {"EXTNAME", "Segment00", ""}, {"DATASEC", "[11:522,1:2002]", ""},
             {"ZHECKSUM", "PVRnRTRlPTRlPTRl", ""}, {"ZDATASUM", "3917713802", ""},
             {"CHECKSUM", "9cA2Eb209b80Cb80", ""}, {"DATASUM", "4065063299", ""}})
        table.append(r);

    const Metadata h = io::uncompressedImageHeader(table);
    std::vector<std::string> keys;
    for (const auto& r : h.records()) keys.push_back(r.key);
    const std::vector<std::string> expected{"XTENSION", "BITPIX", "NAXIS",   "NAXIS1",   "NAXIS2",
                                            "PCOUNT",   "GCOUNT", "BSCALE",  "BZERO",    "EXTNAME",
                                            "DATASEC",  "CHECKSUM", "DATASUM"};
    FV_CHECK(keys == expected);
    FV_CHECK(h.value("XTENSION") == std::string("IMAGE"));
    FV_CHECK(h.number("BITPIX") == 16.0);
    FV_CHECK(h.number("NAXIS1") == 550.0 && h.number("NAXIS2") == 2080.0);
    FV_CHECK(h.number("PCOUNT") == 0.0);
    FV_CHECK(h.number("BZERO") == 32768.0);
    FV_CHECK(h.value("CHECKSUM") == std::string("PVRnRTRlPTRlPTRl"));   // the image's, not the table's

    // A compressed primary image keeps SIMPLE and gets no PCOUNT/GCOUNT.
    Metadata primaryTable;
    for (const char* k : {"XTENSION", "BITPIX", "NAXIS", "NAXIS1", "NAXIS2", "PCOUNT", "GCOUNT", "TFIELDS"})
        primaryTable.append({k, "0", ""});
    primaryTable.append({"ZSIMPLE", "T", ""});
    primaryTable.append({"ZBITPIX", "-32", ""});
    primaryTable.append({"ZNAXIS", "1", ""});
    primaryTable.append({"ZNAXIS1", "10", ""});
    const Metadata p = io::uncompressedImageHeader(primaryTable);
    FV_CHECK(p.records().at(0).key == "SIMPLE");
    FV_CHECK(p.find("PCOUNT") == nullptr && p.find("XTENSION") == nullptr);
    FV_CHECK(p.number("NAXIS1") == 10.0);
}

// End to end: a compressed uint16 image whose BSCALE/BZERO were moved ahead
// of ZIMAGE, as in the LSST file that first exposed the problem.
void testCompressedWithReorderedKeywords() {
    const fs::path path = tempDir() / "reordered.fits";
    std::vector<unsigned short> px(40 * 30);
    for (std::size_t i = 0; i < px.size(); ++i) px[i] = static_cast<unsigned short>(40000 + i);
    {
        Writer w(path);
        fits_set_compression_type(w.f, RICE_1, &w.status);
        w.image(USHORT_IMG, {40, 30});
        w.pixels<unsigned short>(TUSHORT, px);
        FV_CHECK(w.status == 0);
    }
    {
        // Edit the binary-table header directly: drop BSCALE/BZERO and
        // re-insert them right after TFIELDS (card 8).
        fitsfile* f = nullptr;
        int status = 0;
        int type = 0;
        fits_open_file(&f, path.string().c_str(), READWRITE, &status);
        fits_movabs_hdu(f, 2, &type, &status);
        int s = 0;
        fits_delete_key(f, "BSCALE", &s);
        s = 0;
        fits_delete_key(f, "BZERO", &s);
        fits_clear_errmsg();
        char bscale[] = "BSCALE  =                    1";
        char bzero[] = "BZERO   =                32768";
        fits_insert_record(f, 9, bscale, &status);
        fits_insert_record(f, 10, bzero, &status);
        fits_close_file(f, &status);
        FV_CHECK(status == 0);
    }
    FitsFile file = FitsFile::open(path.string());
    FV_CHECK(file.hdus().at(1).compressed);
    FV_CHECK(file.hdus().at(1).pixelTypeName() == "uint16");
    const Metadata header = file.readHeader(1);
    FV_CHECK(header.number("BITPIX") == 16.0 && header.number("BZERO") == 32768.0);
    auto doc = file.readImage(1);
    FV_CHECK(doc->image().DataType() == dip::DT_UINT16);
    const PlaneView view = planeView(*doc);
    FV_CHECK(sampleAt(view, 0, 0) == 40000.0);
    FV_CHECK(sampleAt(view, 39, 29) == 40000.0 + 40 * 30 - 1);
}

void testSectionParsing() {
    using io::HeaderSection;
    FV_CHECK(io::parseHeaderSection("[11:522,1:2002]") == (HeaderSection{11, 522, 1, 2002}));
    FV_CHECK(io::parseHeaderSection(" [ 11 : 522 , 1 : 2002 ] ") == (HeaderSection{11, 522, 1, 2002}));
    const auto flipped = io::parseHeaderSection("[512:1,2002:1]");
    FV_CHECK(flipped && flipped->flippedX() && flipped->flippedY());
    for (const char* bad : {"", "[1:2]", "[1:2,3]", "1:2,3:4", "[0:5,1:2]", "[-1:5,1:2]", "[1:2,3:4]x",
                            "[a:2,3:4]", "[1:2,3:4"})
        FV_CHECK(!io::parseHeaderSection(bad));
}

void testSectionRegions() {
    // FITS pixels 11..522 are data pixels 10..521, i.e. edges 9.5..521.5.
    const Region r = io::sectionRegion("DATASEC", {11, 522, 1, 2002});
    FV_CHECK(r.xMin == 9.5 && r.xMax == 521.5 && r.yMin == -0.5 && r.yMax == 2001.5);
    // A flipped section covers the same pixels.
    const Region f = io::sectionRegion("DETSEC", {512, 1, 2002, 1});
    FV_CHECK(f.xMin == -0.5 && f.xMax == 511.5 && f.yMin == -0.5 && f.yMax == 2001.5);
    // A full-image section matches the canvas bounds of a 550 x 2080 image.
    const Region full = io::sectionRegion("TRIMSEC", {1, 550, 1, 2080});
    FV_CHECK(full.xMin == -0.5 && full.xMax == 549.5 && full.yMax == 2079.5);

    Metadata header;
    header.append({"EXTNAME", "Segment00", ""});
    header.append({"DATASEC", "[11:522,1:2002]", ""});
    header.append({"DETSEC", "[512:1,1:2002]", ""});
    header.append({"BIASSEC", "[523:544,1:2002]", ""});
    header.append({"DATASEC", "[1:2,1:2]", "duplicate: ignored"});
    header.append({"DETSIZE", "[1:4096,1:4004]", "not a *SEC keyword"});
    header.append({"OSCANSEC", "garbage", "unparsable: ignored"});
    header.append({"PRESCSEC", "[1:10,1:2002]", ""});
    const auto regions = io::headerSectionRegions(header);
    std::vector<std::string> names;
    for (const auto& reg : regions) names.push_back(reg.name);
    FV_CHECK((names == std::vector<std::string>{"DATASEC", "DETSEC", "BIASSEC", "PRESCSEC"}));
    FV_CHECK(regions[0].visible && regions[0].source == "header" && regions[0].description == "[11:522,1:2002]");
    FV_CHECK(regions[0].xMax == 521.5);
    FV_CHECK(!regions[1].visible && regions[1].style.dashed);   // detector frame: off, dashed
    FV_CHECK(regions[2].visible);
    FV_CHECK(!regions[3].visible);                              // unknown keyword: off by default
    FV_CHECK(!(regions[0].style.color == regions[2].style.color));
    FV_CHECK(io::isImageFrameSection("DATASEC") && !io::isImageFrameSection("DETSEC"));
}

void testUnreadableSections() {
    FV_CHECK(io::sectionProblem("[11:522,1:2002]").empty());
    // numpy-style sections with steps and negative indices (seen in DEIMOS-upgrade test data)
    FV_CHECK(io::sectionProblem("[2:4105:1,51:1074:1]") == "has a third (step) field per axis, as in start:stop:step");
    FV_CHECK(io::sectionProblem("[2:4105:1,-50:-1075:-1]") ==
             "has a third (step) field per axis, as in start:stop:step; "
             "has zero or negative pixel indices (FITS pixels start at 1)");
    FV_CHECK(io::sectionProblem("[1:2,3:4,5:6]") == "has 3 axes instead of 2");
    FV_CHECK(io::sectionProblem("[1:2,3]") == "has an axis that is not a range a:b");
    FV_CHECK(io::sectionProblem("[a:2,3:4]") == "has values that are not integers");
    FV_CHECK(io::sectionProblem("1:2,3:4") == "is not enclosed in [ ]");

    Metadata header;
    header.append({"DETSEC", "[2:4105:1,51:1074:1]", ""});
    header.append({"BIASSEC", "[2:4105:1,-1074:1094:1]", ""});
    header.append({"DATASEC", "[11:522,1:2002]", "readable: not listed"});
    header.append({"EXPOSEC", "30", "not a section: not listed"});
    header.append({"DETSEC", "[1:2,1:2]", "duplicate: ignored"});
    const auto bad = io::unreadableHeaderSections(header);
    FV_CHECK(bad.size() == 2 && bad[0].keyword == "DETSEC" && bad[1].keyword == "BIASSEC");
    FV_CHECK(bad[0].value == "[2:4105:1,51:1074:1]" && !bad[0].reason.empty() && bad[0].layer.empty());
}

void testMissingFile() {
    FV_CHECK_THROWS(FitsFile::open((tempDir() / "does-not-exist.fits").string()), FitsError);
}

} // namespace

int main() {
    test::run("unsigned 16-bit", testUnsigned16);
    test::run("float cube with NaN", testFloatCubeWithNaN);
    test::run("BLANK keyword", testBlank);
    test::run("scaled integer -> float", testScaledIntegerBecomesFloat);
    test::run("extensions and header", testExtensionsAndHeader);
    test::run("tile-compressed image", testTileCompressed);
    test::run("compressed header translation", testCompressedHeaderTranslation);
    test::run("compressed, keywords reordered", testCompressedWithReorderedKeywords);
    test::run("section parsing", testSectionParsing);
    test::run("section regions", testSectionRegions);
    test::run("unreadable sections", testUnreadableSections);
    test::run("missing file", testMissingFile);
    std::error_code ec;
    fs::remove_all(tempDir(), ec);
    return test::report();
}
