// NumPy .npy reading: header parsing (versions, Python-2 shapes), dtypes,
// byte order, Fortran order, orientation, planes, and errors. Test files are
// written byte by byte, so numpy is not needed.

#include "testing.h"

#include "fv/core/io/FitsFile.h"
#include "fv/core/io/ImageFile.h"
#include "fv/core/io/Mosaic.h"
#include "fv/core/io/NpyFile.h"

#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace fv;
using fv::io::NpyError;
using fv::io::NpyFile;

namespace {

fs::path tempDir() {
    static const fs::path dir = [] {
        std::random_device rd;
        fs::path d = fs::temp_directory_path() / ("fvoyager-npy-test-" + std::to_string(rd()));
        fs::create_directories(d);
        return d;
    }();
    return dir;
}

using Bytes = std::vector<unsigned char>;

/// Appends `value` as `size` bytes in the given byte order.
template <typename T>
void put(Bytes& out, T value, bool bigEndian = false) {
    unsigned char b[sizeof(T)];
    std::memcpy(b, &value, sizeof(T));
    const bool hostLittle = [] {
        const std::uint16_t one = 1;
        unsigned char c;
        std::memcpy(&c, &one, 1);
        return c == 1;
    }();
    const bool reverse = hostLittle == bigEndian;
    for (std::size_t i = 0; i < sizeof(T); ++i) out.push_back(b[reverse ? sizeof(T) - 1 - i : i]);
}

/// Writes a .npy file: magic, version, the dict padded as numpy pads it
/// (data offset a multiple of 64), then `data`.
fs::path writeNpy(const std::string& name, const std::string& dict, const Bytes& data, int major = 1) {
    const std::size_t preamble = major == 1 ? 10 : 12;
    std::string header = dict;
    const std::size_t unpadded = preamble + header.size() + 1;
    header += std::string((64 - unpadded % 64) % 64, ' ') + "\n";

    Bytes file = {0x93, 'N', 'U', 'M', 'P', 'Y', static_cast<unsigned char>(major), 0};
    if (major == 1)
        put<std::uint16_t>(file, static_cast<std::uint16_t>(header.size()));
    else
        put<std::uint32_t>(file, static_cast<std::uint32_t>(header.size()));
    file.insert(file.end(), header.begin(), header.end());
    file.insert(file.end(), data.begin(), data.end());

    const fs::path path = tempDir() / name;
    std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(file.data()),
                                                static_cast<std::streamsize>(file.size()));
    return path;
}

double at(const dip::Image& img, dip::uint x, dip::uint y) { return img.At(x, y).As<double>(); }

void testFloat64COrder() {
    Bytes data;
    for (int i = 0; i < 6; ++i) put<double>(data, i);   // a[r, c] = 3 r + c
    const fs::path path =
        writeNpy("f64.npy", "{'descr': '<f8', 'fortran_order': False, 'shape': (2, 3), }", data);

    FV_CHECK(NpyFile::isNpy(path.string()));
    auto file = io::openImageFile(path.string());
    FV_CHECK(file->formatName() == "NumPy");
    FV_CHECK(file->hdus().size() == 1);
    FV_CHECK((file->hdus()[0].axes == std::vector<long long>{3, 2}));
    FV_CHECK(file->hdus()[0].pixelTypeName() == "float64");
    FV_CHECK(file->hdus()[0].describe().find("3 x 2  float64") != std::string::npos);
    FV_CHECK(file->defaultImageHdu() == 0);
    FV_CHECK(io::mosaicHdus(*file).size() == 1);

    auto doc = file->readImage(0);
    FV_CHECK(doc->image().DataType() == dip::DT_DFLOAT);
    FV_CHECK(doc->width() == 3 && doc->height() == 2 && doc->planeCount() == 1);
    // Last numpy axis is x; numpy row 0 is image row y = 0 (origin='lower').
    FV_CHECK_NEAR(at(doc->image(), 0, 0), 0, 0);
    FV_CHECK_NEAR(at(doc->image(), 2, 0), 2, 0);
    FV_CHECK_NEAR(at(doc->image(), 0, 1), 3, 0);
    FV_CHECK_NEAR(at(doc->image(), 2, 1), 5, 0);
    FV_CHECK(doc->displayName() == "f64.npy");
    FV_CHECK(doc->metadata().value("DTYPE") == "<f8");
    FV_CHECK(doc->metadata().value("SHAPE") == "(2, 3)");
}

void testFortranBigEndianInt16() {
    // v(r, c) = 100 r + c, stored column-major and big-endian.
    Bytes data;
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 2; ++r) put<std::int16_t>(data, static_cast<std::int16_t>(100 * r + c), true);
    const fs::path path =
        writeNpy("i2f.npy", "{'descr': '>i2', 'fortran_order': True, 'shape': (2, 3), }", data);

    NpyFile file = NpyFile::open(path.string());
    FV_CHECK(file.header().fortranOrder);
    FV_CHECK((file.hdus()[0].axes == std::vector<long long>{3, 2}));
    FV_CHECK(file.hdus()[0].pixelTypeName() == "int16");
    auto doc = file.readImage(0);
    FV_CHECK(doc->image().DataType() == dip::DT_SINT16);
    FV_CHECK(doc->width() == 3 && doc->height() == 2);
    for (dip::uint r = 0; r < 2; ++r)
        for (dip::uint c = 0; c < 3; ++c) FV_CHECK_NEAR(at(doc->image(), c, r), 100.0 * r + c, 0);
}

void testVersion2Cube() {
    Bytes data;
    for (int i = 0; i < 12; ++i) data.push_back(static_cast<unsigned char>(i));   // a[z, y, x] = 6 z + 3 y + x
    const fs::path path =
        writeNpy("cube.npy", "{'descr': '|u1', 'fortran_order': False, 'shape': (2, 2, 3), }", data, 2);

    NpyFile file = NpyFile::open(path.string());
    FV_CHECK(file.header().majorVersion == 2);
    FV_CHECK((file.hdus()[0].axes == std::vector<long long>{3, 2, 2}));
    auto doc = file.readImage(0);
    FV_CHECK(doc->image().DataType() == dip::DT_UINT8);
    FV_CHECK(doc->planeCount() == 2);
    FV_CHECK_NEAR(doc->image().At(2, 1, 1).As<double>(), 11, 0);
    FV_CHECK_NEAR(doc->image().At(1, 0, 1).As<double>(), 7, 0);
}

void testBoolAndOneDimensional() {
    const fs::path mask = writeNpy("mask.npy", "{'descr': '|b1', 'fortran_order': False, 'shape': (2, 2), }",
                                   Bytes{1, 0, 0, 1});
    auto doc = NpyFile::open(mask.string()).readImage(0);
    FV_CHECK(doc->image().DataType() == dip::DT_BIN);
    FV_CHECK_NEAR(at(doc->image(), 0, 0), 1, 0);
    FV_CHECK_NEAR(at(doc->image(), 1, 0), 0, 0);

    Bytes data;
    for (int i = 0; i < 5; ++i) put<float>(data, static_cast<float>(i));
    const fs::path line = writeNpy("line.npy", "{'descr': '<f4', 'fortran_order': False, 'shape': (5,), }", data);
    NpyFile file = NpyFile::open(line.string());
    FV_CHECK((file.hdus()[0].axes == std::vector<long long>{5}));
    FV_CHECK(file.defaultImageHdu() == 0);   // the 1-D fallback
    FV_CHECK(file.readHeader(0).value("SHAPE") == "(5,)");
}

void testNoImageData() {
    Bytes data;
    put<double>(data, 4.0);
    const fs::path scalar = writeNpy("scalar.npy", "{'descr': '<f8', 'fortran_order': False, 'shape': (), }", data);
    NpyFile file = NpyFile::open(scalar.string());
    FV_CHECK(file.defaultImageHdu() == -1);
    FV_CHECK_THROWS(file.readImage(0), NpyError);

    const fs::path empty = writeNpy("empty.npy", "{'descr': '<f8', 'fortran_order': False, 'shape': (0, 3), }", {});
    FV_CHECK(NpyFile::open(empty.string()).defaultImageHdu() == -1);
}

void testHeaderParsing() {
    // Python 2 numpy wrote longs with an L suffix; keys may come in any order.
    Bytes data(6 * 4, 0);
    const fs::path path =
        writeNpy("py2.npy", "{'shape': (2L, 3L), 'fortran_order': False, 'descr': '<i4'}", data);
    NpyFile file = NpyFile::open(path.string());
    FV_CHECK((file.header().shape == std::vector<std::uint64_t>{2, 3}));
    FV_CHECK(file.header().descr == "<i4");
    FV_CHECK(file.header().dataOffset % 64 == 0);
}

void testErrors() {
    const std::string ok = "'fortran_order': False, 'shape': (2, 2), }";
    // Structured arrays and float16 cannot be shown.
    FV_CHECK_THROWS(NpyFile::open(writeNpy("rec.npy", "{'descr': [('a', '<f4')], " + ok, Bytes(16)).string()),
                    NpyError);
    FV_CHECK_THROWS(NpyFile::open(writeNpy("f16.npy", "{'descr': '<f2', " + ok, Bytes(8)).string()), NpyError);
    // Data shorter than the shape needs.
    FV_CHECK_THROWS(NpyFile::open(writeNpy("short.npy", "{'descr': '<f8', " + ok, Bytes(8)).string()), NpyError);
    // Malformed dict, missing key.
    FV_CHECK_THROWS(NpyFile::open(writeNpy("bad.npy", "{'descr': '<f8', 'shape': (2, 2)}", Bytes(32)).string()),
                    NpyError);
    FV_CHECK_THROWS(NpyFile::open(writeNpy("bad2.npy", "{'descr': '<f8' 'shape'", Bytes(32)).string()), NpyError);
    // Unknown format version.
    FV_CHECK_THROWS(NpyFile::open(writeNpy("v9.npy", "{'descr': '<f8', " + ok, Bytes(32), 9).string()), NpyError);

    // Not .npy at all: openImageFile hands it to the FITS reader, which refuses it.
    const fs::path text = tempDir() / "notes.txt";
    std::ofstream(text) << "not an image\n";
    FV_CHECK(!NpyFile::isNpy(text.string()));
    FV_CHECK_THROWS(io::openImageFile(text.string()), io::FitsError);
    FV_CHECK_THROWS(NpyFile::open((tempDir() / "missing.npy").string()), NpyError);
}

} // namespace

// "file.fits[1]", as ds9 takes it (io::splitEntrySuffix / parseEntrySpec).
void testEntrySpec() {
    auto spec = io::splitEntrySuffix("/d/flat.fits[1]");
    FV_CHECK(spec.path == "/d/flat.fits" && spec.hdu == 1 && spec.name.empty() && spec.picked());
    spec = io::splitEntrySuffix("flat.fits[ AMPE ]");
    FV_CHECK(spec.path == "flat.fits" && !spec.hdu && spec.name == "AMPE");
    spec = io::splitEntrySuffix("flat.fits['AMPE']");
    FV_CHECK(spec.name == "AMPE");
    spec = io::splitEntrySuffix("run.h5[/entry/data]");
    FV_CHECK(spec.path == "run.h5" && spec.name == "/entry/data");
    for (const char* plain : {"flat.fits", "flat.fits[]", "[1]", "a]"}) {
        spec = io::splitEntrySuffix(plain);
        FV_CHECK(spec.path == plain && !spec.picked());
    }
    // A file really named with brackets opens as itself.
    const fs::path odd = fs::temp_directory_path() / "fv_entry_spec.npy[2]";
    std::ofstream(odd) << "x";
    spec = io::parseEntrySpec(odd.string());
    FV_CHECK(spec.path == odd.string() && !spec.picked());
    fs::remove(odd);
    spec = io::parseEntrySpec(odd.string());
    FV_CHECK(spec.hdu == 2);
}

int main() {
    test::run("float64, C order", testFloat64COrder);
    test::run("int16, big-endian, Fortran order", testFortranBigEndianInt16);
    test::run("version 2.0 header, uint8 cube", testVersion2Cube);
    test::run("bool and 1-D arrays", testBoolAndOneDimensional);
    test::run("arrays without image data", testNoImageData);
    test::run("header parsing", testHeaderParsing);
    test::run("errors", testErrors);
    test::run("file[entry] names", testEntrySpec);
    std::error_code ec;
    fs::remove_all(tempDir(), ec);
    return test::report();
}
