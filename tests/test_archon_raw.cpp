// Archon GUI .raw frames: the size from the file name, the bit depth from
// the file size, pixel order and orientation, and errors. Test files are
// written byte by byte.

#include "testing.h"

#include "fv/core/io/ArchonRawFile.h"
#include "fv/core/io/FitsFile.h"
#include "fv/core/io/ImageFile.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace fv;
using fv::io::ArchonRawError;
using fv::io::ArchonRawFile;
using fv::io::parseArchonRawName;

namespace {

fs::path tempDir() {
    static const fs::path dir = [] {
        std::random_device rd;
        fs::path d = fs::temp_directory_path() / ("fvoyager-archon-raw-test-" + std::to_string(rd()));
        fs::create_directories(d);
        return d;
    }();
    return dir;
}

using Bytes = std::vector<unsigned char>;

/// Appends `value` little-endian, as the Archon GUI writes it.
void putLittle(Bytes& out, std::uint64_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) out.push_back(static_cast<unsigned char>(value >> (8 * i)));
}

fs::path writeFile(const std::string& name, const Bytes& data) {
    const fs::path path = tempDir() / name;
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(data.data()),
                                                static_cast<std::streamsize>(data.size()));
    return path;
}

double at(const dip::Image& img, dip::uint x, dip::uint y) { return img.At(x, y).As<double>(); }

void testNames() {
    auto n = parseArchonRawName("deimos_8752x8248_12.raw");
    FV_CHECK(n && n->stem == "deimos" && n->width == 8752 && n->height == 8248 && n->frame == 12);
    // Underscores in the stem, upper-case extension and X.
    n = parseArchonRawName("my_test_frame_100X20_3.RAW");
    FV_CHECK(n && n->stem == "my_test_frame" && n->width == 100 && n->height == 20 && n->frame == 3);
    // No frame number.
    n = parseArchonRawName("image_4x3.raw");
    FV_CHECK(n && n->stem == "image" && n->width == 4 && n->height == 3 && !n->frame);

    FV_CHECK(!parseArchonRawName("image_4x3_1.fits"));
    FV_CHECK(!parseArchonRawName("capture_raw.raw"));     // a raw ADC capture: no size
    FV_CHECK(!parseArchonRawName("image_4x3_raw.raw"));
    FV_CHECK(!parseArchonRawName("image_0x3_1.raw"));     // empty
    FV_CHECK(!parseArchonRawName("image_4x_1.raw"));
    FV_CHECK(!parseArchonRawName("image_-4x3_1.raw"));
    FV_CHECK(!parseArchonRawName("12.raw"));
    FV_CHECK(!parseArchonRawName("image_99999999999x3_1.raw"));   // beyond any detector
}

void test16Bit() {
    // 4 x 3: buffer pixel k of line j holds 10 j + k; line 0 is FITS row 1, our row 0.
    Bytes data;
    for (int j = 0; j < 3; ++j)
        for (int k = 0; k < 4; ++k) putLittle(data, static_cast<std::uint64_t>(10 * j + k + 60000), 2);
    const fs::path path = writeFile("frame_4x3_7.raw", data);

    std::unique_ptr<io::ImageFile> file = io::openImageFile(path.string());
    FV_CHECK(file->formatName() == "Archon raw");
    FV_CHECK(file->hdus().size() == 1 && file->defaultImageHdu() == 0);
    FV_CHECK(file->hdus()[0].axes == (std::vector<long long>{4, 3}) && file->hdus()[0].pixelType == "uint16");

    auto doc = file->readImage(0);
    const dip::Image& img = doc->image();
    FV_CHECK(img.DataType() == dip::DT_UINT16 && img.Size(0) == 4 && img.Size(1) == 3);
    FV_CHECK(at(img, 0, 0) == 60000 && at(img, 3, 0) == 60003 && at(img, 0, 2) == 60020 && at(img, 3, 2) == 60023);
    FV_CHECK(doc->displayName() == "frame_4x3_7.raw");
    const MetadataRecord* frame = doc->metadata().find("FRAMENUM");
    FV_CHECK(frame && frame->value == "7");
}

void testHdr32Bit() {
    // 2 x 2 HDR words: the full 32 bits survive (the plugin rescales them).
    Bytes data;
    const std::uint32_t words[] = {0x00010000u, 0x8000ffffu, 0xfffe0001u, 0x12345678u};
    for (std::uint32_t w : words) putLittle(data, w, 4);
    ArchonRawFile file = ArchonRawFile::open(writeFile("hdr_2x2_1.raw", data).string());
    FV_CHECK(file.bitsPerPixel() == 32);
    auto doc = file.readImage(0);
    const dip::Image& img = doc->image();
    FV_CHECK(img.DataType() == dip::DT_UINT32);
    FV_CHECK(img.At(0, 0).As<dip::uint32>() == 0x00010000u && img.At(1, 0).As<dip::uint32>() == 0x8000ffffu);
    FV_CHECK(img.At(0, 1).As<dip::uint32>() == 0xfffe0001u && img.At(1, 1).As<dip::uint32>() == 0x12345678u);
}

void testErrors() {
    // A size matching neither 16 nor 32 bits.
    FV_CHECK_THROWS(ArchonRawFile::open(writeFile("odd_4x3_1.raw", Bytes(25)).string()), ArchonRawError);
    FV_CHECK_THROWS(io::openImageFile(writeFile("short_4x3_1.raw", Bytes(23)).string()), ArchonRawError);
    // A .raw without a size in its name is refused here, not handed to CFITSIO.
    FV_CHECK_THROWS(io::openImageFile(writeFile("capture_raw.raw", Bytes(24)).string()), ArchonRawError);
    FV_CHECK_THROWS(ArchonRawFile::open((tempDir() / "missing_4x3_1.raw").string()), ArchonRawError);
    // Other extensions are not taken: a sized name alone is not enough.
    FV_CHECK_THROWS(io::openImageFile(writeFile("frame_4x3_1.dat", Bytes(24)).string()), io::FitsError);

    ArchonRawFile file = ArchonRawFile::open(writeFile("ok_4x3_1.raw", Bytes(24)).string());
    FV_CHECK_THROWS(file.readImage(1), ArchonRawError);
    FV_CHECK_THROWS(file.readHeader(1), ArchonRawError);
}

} // namespace

int main() {
    test::run("file names", testNames);
    test::run("16-bit frame", test16Bit);
    test::run("32-bit HDR frame", testHdr32Bit);
    test::run("errors", testErrors);
    std::error_code ec;
    fs::remove_all(tempDir(), ec);
    return test::report();
}
