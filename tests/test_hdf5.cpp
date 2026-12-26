// HDF5 and MATLAB v7.3 reading: dataset listing, types (byte order, float16
// is not tested: needs HDF5 >= 1.14.4), complex and bool conventions,
// attributes, layout, fill values, MATLAB classes and orientation, and the
// refusal of old MAT-files. Test files are written with the HDF5 C API.

#include "testing.h"

#include "fv/core/io/FilePixels.h"
#include "fv/core/io/Hdf5File.h"
#include "fv/core/io/ImageFile.h"
#include "fv/core/io/Mosaic.h"

#include <hdf5.h>

#include <atomic>
#include <complex>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace fv;
using fv::io::Hdf5Error;
using fv::io::Hdf5File;

namespace {

fs::path tempDir() {
    static const fs::path dir = [] {
        std::random_device rd;
        fs::path d = fs::temp_directory_path() / ("fvoyager-hdf5-test-" + std::to_string(rd()));
        fs::create_directories(d);
        return d;
    }();
    return dir;
}

// --- writing helpers ------------------------------------------------------------

hid_t dataset(hid_t loc, const char* name, hid_t fileType, std::vector<hsize_t> dims, hid_t dcpl = H5P_DEFAULT) {
    const hid_t space = dims.empty() ? H5Screate(H5S_SCALAR)
                                     : H5Screate_simple(static_cast<int>(dims.size()), dims.data(), nullptr);
    const hid_t d = H5Dcreate2(loc, name, fileType, space, H5P_DEFAULT, dcpl, H5P_DEFAULT);
    H5Sclose(space);
    FV_CHECK(d >= 0);
    return d;
}

template <typename T>
void write(hid_t loc, const char* name, hid_t fileType, hid_t memType, std::vector<hsize_t> dims,
           const std::vector<T>& data, hid_t dcpl = H5P_DEFAULT) {
    const hid_t d = dataset(loc, name, fileType, std::move(dims), dcpl);
    FV_CHECK(H5Dwrite(d, memType, H5S_ALL, H5S_ALL, H5P_DEFAULT, data.data()) >= 0);
    H5Dclose(d);
}

void stringAttribute(hid_t obj, const char* name, const std::string& value, bool variable) {
    const hid_t type = H5Tcopy(H5T_C_S1);
    H5Tset_size(type, variable ? H5T_VARIABLE : value.size());
    const hid_t space = H5Screate(H5S_SCALAR);
    const hid_t a = H5Acreate2(obj, name, type, space, H5P_DEFAULT, H5P_DEFAULT);
    const char* text = value.c_str();
    FV_CHECK(H5Awrite(a, type, variable ? static_cast<const void*>(&text) : static_cast<const void*>(text)) >= 0);
    H5Aclose(a);
    H5Sclose(space);
    H5Tclose(type);
}

template <typename T>
void numberAttribute(hid_t obj, const char* name, hid_t type, const std::vector<T>& values) {
    const hsize_t n = values.size();
    const hid_t space = n == 1 ? H5Screate(H5S_SCALAR) : H5Screate_simple(1, &n, nullptr);
    const hid_t a = H5Acreate2(obj, name, type, space, H5P_DEFAULT, H5P_DEFAULT);
    FV_CHECK(H5Awrite(a, type, values.data()) >= 0);
    H5Aclose(a);
    H5Sclose(space);
}

const io::ImageFileEntry* find(const io::ImageFile& file, const std::string& path) {
    for (const auto& e : file.hdus())
        if (e.extName == path) return &e;
    return nullptr;
}

double at(const dip::Image& img, dip::uint x, dip::uint y) { return img.At(x, y).As<double>(); }

// --- plain HDF5 -----------------------------------------------------------------

fs::path writePlainFile(bool deflate) {
    const fs::path path = tempDir() / "plain.h5";
    const hid_t f = H5Fcreate(path.string().c_str(), H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);

    stringAttribute(f, "instrument", "DEIMOS", true);   // the file's own attribute
    const hid_t entry = H5Gcreate2(f, "entry", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    stringAttribute(entry, "exposure", "b0124", true);   // a group's
    const hid_t image = dataset(entry, "image", H5T_STD_U16LE, {2, 3});   // a[r, c] = 3 r + c
    const std::vector<std::uint16_t> pixels = {0, 1, 2, 3, 4, 5};
    FV_CHECK(H5Dwrite(image, H5T_NATIVE_UINT16, H5S_ALL, H5S_ALL, H5P_DEFAULT, pixels.data()) >= 0);
    stringAttribute(image, "units", "counts", true);
    stringAttribute(image, "detector", "ccd07", false);
    numberAttribute<int>(image, "gain", H5T_NATIVE_INT, {4});
    numberAttribute<double>(image, "pos", H5T_NATIVE_DOUBLE, {1.5, 2.5});
    H5Dclose(image);
    H5Gclose(entry);

    // Big-endian float cube, chunked and (if available) deflated.
    const hid_t dcpl = H5Pcreate(H5P_DATASET_CREATE);
    const hsize_t chunk[3] = {1, 2, 3};
    H5Pset_chunk(dcpl, 3, chunk);
    if (deflate) H5Pset_deflate(dcpl, 4);
    std::vector<float> cube(12);
    for (int i = 0; i < 12; ++i) cube[static_cast<std::size_t>(i)] = static_cast<float>(i);   // a[z, y, x] = 6 z + 3 y + x
    write(f, "stack", H5T_IEEE_F32BE, H5T_NATIVE_FLOAT, {2, 2, 3}, cube, dcpl);
    H5Pclose(dcpl);

    // h5py conventions: complex as {r, i}, bool as an int8 enum.
    const hid_t complexType = H5Tcreate(H5T_COMPOUND, 16);
    H5Tinsert(complexType, "r", 0, H5T_NATIVE_DOUBLE);
    H5Tinsert(complexType, "i", 8, H5T_NATIVE_DOUBLE);
    write(f, "z", complexType, complexType, {1, 2}, std::vector<std::complex<double>>{{1, 2}, {3, -4}});
    H5Tclose(complexType);

    const hid_t boolType = H5Tenum_create(H5T_NATIVE_INT8);
    const std::int8_t no = 0, yes = 1;
    H5Tenum_insert(boolType, "FALSE", &no);
    H5Tenum_insert(boolType, "TRUE", &yes);
    write(f, "mask", boolType, boolType, {2, 2}, std::vector<std::int8_t>{1, 0, 0, 1});
    H5Tclose(boolType);

    // Integer data with a netCDF-style fill value.
    const hid_t filled = dataset(f, "filled", H5T_NATIVE_INT16, {2, 2});
    const std::vector<std::int16_t> withFill = {-1, 2, 3, 4};
    H5Dwrite(filled, H5T_NATIVE_INT16, H5S_ALL, H5S_ALL, H5P_DEFAULT, withFill.data());
    numberAttribute<std::int16_t>(filled, "_FillValue", H5T_NATIVE_INT16, {-1});
    H5Dclose(filled);

    // No image: a string and a scalar.
    const hid_t textType = H5Tcopy(H5T_C_S1);
    H5Tset_size(textType, 5);
    write(f, "title", textType, textType, {}, std::vector<char>{'h', 'e', 'l', 'l', 'o'});
    H5Tclose(textType);
    write(f, "scalar", H5T_NATIVE_DOUBLE, H5T_NATIVE_DOUBLE, {}, std::vector<double>{7});

    H5Fclose(f);
    return path;
}

/// Mosaics are placed by the sizes listed, before anything is read.
void checkListedSizes(io::ImageFile& file) {
    for (int hdu : io::mosaicHdus(file)) {
        const auto& axes = file.hdus()[static_cast<std::size_t>(hdu)].axes;
        const auto read = file.readImage(hdu);
        std::size_t planes = 1;
        for (std::size_t i = 2; i < axes.size(); ++i) planes *= static_cast<std::size_t>(axes[i]);
        FV_CHECK(read->width() == static_cast<std::size_t>(axes[0]) && read->height() == static_cast<std::size_t>(axes[1]) &&
                 read->planeCount() == planes);
    }
}

void testPlainFile() {
    const bool deflate = H5Zfilter_avail(H5Z_FILTER_DEFLATE) > 0;
    const fs::path path = writePlainFile(deflate);
    FV_CHECK(Hdf5File::isHdf5(path.string()));
    auto file = io::openImageFile(path.string());
    FV_CHECK(file->formatName() == "HDF5");
    // The root, the group and 7 datasets, in tree order: a group before
    // what it holds, siblings by name.
    FV_CHECK(file->hdus().size() == 9);
    std::vector<std::string> names;
    for (const auto& h : file->hdus()) names.push_back(h.extName);
    FV_CHECK((names == std::vector<std::string>{"/", "/entry", "/entry/image", "/filled", "/mask", "/scalar", "/stack",
                                                "/title", "/z"}));
    for (std::size_t i = 0; i < file->hdus().size(); ++i) FV_CHECK(file->hdus()[i].index == static_cast<int>(i));
    FV_CHECK(file->hdus()[0].parent == -1 && file->hdus()[1].parent == 0 && file->hdus()[2].parent == 1 &&
             file->hdus()[3].parent == 0);
    FV_CHECK(file->hdus()[1].kindName == "group" && !file->hdus()[1].hasImageData());
    FV_CHECK(file->readHeader(0).value("instrument") == "DEIMOS");
    FV_CHECK(file->readHeader(0).value("PATH") == "/");
    FV_CHECK(file->readHeader(1).value("exposure") == "b0124");
    FV_CHECK_THROWS(file->readImage(1), Hdf5Error);
    FV_CHECK(file->findHdu("/entry/image") == 2 && file->findHdu("/ENTRY/IMAGE") == 2 && file->findHdu("/nope") == -1);

    const auto* image = find(*file, "/entry/image");
    FV_CHECK(image != nullptr);
    if (!image) return;
    FV_CHECK(image->kind == io::EntryKind::Image && image->kindName == "dataset");
    FV_CHECK((image->axes == std::vector<long long>{3, 2}));
    FV_CHECK(image->pixelTypeName() == "uint16");
    const int first = file->defaultImageHdu();
    FV_CHECK(first >= 0 && file->hdus()[static_cast<std::size_t>(first)].axes.size() >= 2);

    auto doc = file->readImage(image->index);
    FV_CHECK(doc->image().DataType() == dip::DT_UINT16);
    FV_CHECK(doc->width() == 3 && doc->height() == 2);
    FV_CHECK_NEAR(at(doc->image(), 2, 0), 2, 0);   // last HDF5 axis is x, row 0 at y = 0
    FV_CHECK_NEAR(at(doc->image(), 0, 1), 3, 0);
    FV_CHECK(doc->displayName() == "plain.h5[" + std::to_string(image->index) + "] /entry/image");
    const Metadata& m = doc->metadata();
    FV_CHECK(m.value("PATH") == "/entry/image");
    FV_CHECK(m.value("SHAPE") == "(2, 3)");
    FV_CHECK(m.value("LAYOUT") == "contiguous");
    FV_CHECK(m.value("units") == "counts");
    FV_CHECK(m.value("detector") == "ccd07");
    FV_CHECK(m.value("gain") == "4");
    FV_CHECK(m.value("pos") == "[1.5, 2.5]");

    const auto* stack = find(*file, "/stack");
    FV_CHECK(stack && stack->pixelTypeName() == "float32");
    auto cube = file->readImage(stack->index);
    FV_CHECK(cube->image().DataType() == dip::DT_SFLOAT);
    FV_CHECK(cube->planeCount() == 2);
    FV_CHECK_NEAR(cube->image().At(2, 1, 1).As<double>(), 11, 0);   // byte-swapped correctly
    FV_CHECK(cube->metadata().value("TYPE") == "float32, big-endian");
    FV_CHECK(cube->metadata().value("CHUNKS") == "(1, 2, 3)");
    if (deflate) FV_CHECK(cube->metadata().value("FILTERS").value_or("").find("deflate") != std::string::npos);

    const auto* z = find(*file, "/z");
    FV_CHECK(z && z->pixelTypeName() == "complex128");
    auto complex = file->readImage(z->index);
    FV_CHECK(complex->image().DataType() == dip::DT_DCOMPLEX);
    const auto value = complex->image().At(1, 0).As<dip::dcomplex>();
    FV_CHECK_NEAR(value.real(), 3, 0);
    FV_CHECK_NEAR(value.imag(), -4, 0);

    const auto* mask = find(*file, "/mask");
    FV_CHECK(mask && mask->pixelTypeName() == "bool");
    auto bits = file->readImage(mask->index);
    FV_CHECK(bits->image().DataType() == dip::DT_BIN);
    FV_CHECK_NEAR(at(bits->image(), 0, 0), 1, 0);
    FV_CHECK_NEAR(at(bits->image(), 1, 0), 0, 0);

    const auto* filled = find(*file, "/filled");
    auto withBlank = file->readImage(filled->index);
    FV_CHECK(withBlank->blankValue() == -1.0);

    const auto* title = find(*file, "/title");
    FV_CHECK(title && title->kind == io::EntryKind::Other && title->kindName == "string");
    FV_CHECK(!title->hasImageData());
    FV_CHECK_THROWS(file->readImage(title->index), Hdf5Error);
    FV_CHECK(file->readHeader(title->index).value("TYPE") == "string[5]");

    const auto* scalar = find(*file, "/scalar");
    FV_CHECK(scalar && !scalar->hasImageData());

    checkListedSizes(*file);
    // image, stack, z (1 x 2), mask, filled: every dataset with two axes.
    FV_CHECK(io::mosaicHdus(*file).size() == 5);
}

// --- MATLAB v7.3 ----------------------------------------------------------------

void matlabClass(hid_t obj, const char* name) { stringAttribute(obj, "MATLAB_class", name, false); }

fs::path writeMatFile() {
    const fs::path path = tempDir() / "vars.mat";
    const hid_t fcpl = H5Pcreate(H5P_FILE_CREATE);
    H5Pset_userblock(fcpl, 512);
    const hid_t f = H5Fcreate(path.string().c_str(), H5F_ACC_TRUNC, fcpl, H5P_DEFAULT);
    H5Pclose(fcpl);

    // A = [1 2 3; 4 5 6]: column-major, so HDF5 dims (3, 2).
    hid_t d = dataset(f, "A", H5T_NATIVE_DOUBLE, {3, 2});
    const std::vector<double> a = {1, 4, 2, 5, 3, 6};
    H5Dwrite(d, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, a.data());
    matlabClass(d, "double");
    H5Dclose(d);

    // B, 2 x 3 x 4: HDF5 dims (4, 3, 2). B(m, n, p) = 100 p + 10 n + m, from 1.
    d = dataset(f, "B", H5T_NATIVE_DOUBLE, {4, 3, 2});
    std::vector<double> b;
    for (int p = 1; p <= 4; ++p)
        for (int n = 1; n <= 3; ++n)
            for (int m = 1; m <= 2; ++m) b.push_back(100 * p + 10 * n + m);
    H5Dwrite(d, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, b.data());
    matlabClass(d, "double");
    H5Dclose(d);

    d = dataset(f, "L", H5T_NATIVE_UINT8, {2, 2});
    const std::vector<std::uint8_t> l = {1, 0, 0, 1};
    H5Dwrite(d, H5T_NATIVE_UINT8, H5S_ALL, H5S_ALL, H5P_DEFAULT, l.data());
    matlabClass(d, "logical");
    H5Dclose(d);

    d = dataset(f, "c", H5T_NATIVE_UINT16, {5, 1});
    const std::vector<std::uint16_t> chars = {'h', 'e', 'l', 'l', 'o'};
    H5Dwrite(d, H5T_NATIVE_UINT16, H5S_ALL, H5S_ALL, H5P_DEFAULT, chars.data());
    matlabClass(d, "char");
    H5Dclose(d);

    d = dataset(f, "e", H5T_NATIVE_UINT64, {2});
    const std::vector<std::uint64_t> emptySize = {0, 0};
    H5Dwrite(d, H5T_NATIVE_UINT64, H5S_ALL, H5S_ALL, H5P_DEFAULT, emptySize.data());
    matlabClass(d, "double");
    numberAttribute<std::uint8_t>(d, "MATLAB_empty", H5T_NATIVE_UINT8, {1});
    H5Dclose(d);

    hid_t g = H5Gcreate2(f, "s", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);   // struct: fields are listed
    matlabClass(g, "struct");
    d = dataset(g, "f", H5T_NATIVE_DOUBLE, {2, 2});
    H5Dwrite(d, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, std::vector<double>(4, 1.0).data());
    matlabClass(d, "double");
    H5Dclose(d);
    H5Gclose(g);

    g = H5Gcreate2(f, "sp", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);   // sparse: one entry, no children
    matlabClass(g, "double");
    numberAttribute<std::uint64_t>(g, "MATLAB_sparse", H5T_NATIVE_UINT64, {3});
    write(g, "data", H5T_NATIVE_DOUBLE, H5T_NATIVE_DOUBLE, {1}, std::vector<double>{5});
    H5Gclose(g);

    g = H5Gcreate2(f, "#refs#", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);   // MATLAB internals: hidden
    write(g, "a", H5T_NATIVE_DOUBLE, H5T_NATIVE_DOUBLE, {2, 2}, std::vector<double>(4, 0.0));
    H5Gclose(g);
    H5Fclose(f);

    // MATLAB's text header at the start of the user block.
    std::string header = "MATLAB 7.3 MAT-file, Platform: GLNXA64, Created on: Tue Dec 15 12:00:00 2026 HDF5 schema 1.00 .";
    header.resize(116, ' ');
    std::fstream out(path, std::ios::in | std::ios::out | std::ios::binary);
    out.write(header.data(), static_cast<std::streamsize>(header.size()));
    return path;
}

void testMatlabFile() {
    const fs::path path = writeMatFile();
    FV_CHECK(Hdf5File::isHdf5(path.string()));
    FV_CHECK(io::matFileHeaderText(path.string()).rfind("MATLAB 7.3 MAT-file", 0) == 0);
    auto file = io::openImageFile(path.string());
    FV_CHECK(file->formatName() == "MATLAB");
    FV_CHECK(find(*file, "/#refs#/a") == nullptr);
    FV_CHECK(find(*file, "/sp/data") == nullptr);
    FV_CHECK(file->hdus().size() == 8);   // A, B, L, c, e, s (a struct), s/f, sp
    const auto* s = find(*file, "/s");
    FV_CHECK(s && s->kindName == "struct" && s->parent == -1);
    const auto* sf = find(*file, "/s/f");
    FV_CHECK(s && sf && sf->parent == s->index);

    const auto* a = find(*file, "/A");
    FV_CHECK(a && a->kindName == "variable" && a->pixelTypeName() == "double");
    FV_CHECK((a->axes == std::vector<long long>{3, 2}));   // 3 columns (x) by 2 rows
    const auto* b = find(*file, "/B");
    FV_CHECK(b && (b->axes == std::vector<long long>{3, 2, 4}));   // and 4 planes
    if (b) {
        auto cube = file->readImage(b->index);
        FV_CHECK(cube->planeCount() == 4);
        FV_CHECK_NEAR(cube->image().At(2, 1, 3).As<double>(), 431, 0);   // B(1, 3, 4): row 1 on top
        FV_CHECK(io::imageBytes(*b) == 24 * sizeof(double));
    }
    checkListedSizes(*file);
    auto doc = file->readImage(a->index);
    FV_CHECK(doc->width() == 3 && doc->height() == 2);
    // As imagesc(A): row 1 at the top (y = 1), columns along x.
    FV_CHECK_NEAR(at(doc->image(), 0, 1), 1, 0);
    FV_CHECK_NEAR(at(doc->image(), 2, 1), 3, 0);
    FV_CHECK_NEAR(at(doc->image(), 0, 0), 4, 0);
    FV_CHECK_NEAR(at(doc->image(), 2, 0), 6, 0);
    FV_CHECK(doc->metadata().value("SIZE") == "2 x 3");
    FV_CHECK(doc->metadata().value("CLASS") == "double");
    FV_CHECK(doc->metadata().value("FORMAT") == "MATLAB 7.3 MAT-file");

    const auto* l = find(*file, "/L");
    FV_CHECK(l && l->pixelTypeName() == "logical");
    FV_CHECK(file->readImage(l->index)->image().DataType() == dip::DT_BIN);

    const auto* c = find(*file, "/c");
    FV_CHECK(c && c->kind == io::EntryKind::Other && c->kindName == "char");
    const auto* e = find(*file, "/e");
    FV_CHECK(e && !e->hasImageData() && e->kindName == "empty double");
    const auto* sp = find(*file, "/sp");
    FV_CHECK(sp && sp->kindName == "sparse double");
    FV_CHECK(file->readHeader(sp->index).value("MATLAB_sparse") == "3");
    FV_CHECK(find(*file, "/s/f") != nullptr);
}

void testOldMatFileAndOthers() {
    const fs::path old = tempDir() / "old.mat";
    {
        std::string header = "MATLAB 5.0 MAT-file, Platform: GLNXA64, Created on: Tue Dec 15 12:00:00 2026";
        header.resize(128, ' ');
        std::ofstream(old, std::ios::binary) << header;
    }
    FV_CHECK(!Hdf5File::isHdf5(old.string()));
    bool explained = false;
    try {
        io::openImageFile(old.string());
    } catch (const Hdf5Error& error) {
        explained = std::string(error.what()).find("-v7.3") != std::string::npos;
    }
    FV_CHECK(explained);

    const fs::path text = tempDir() / "notes.txt";
    std::ofstream(text) << "not an image\n";
    FV_CHECK(!Hdf5File::isHdf5(text.string()));
    FV_CHECK(io::matFileHeaderText(text.string()).empty());
    FV_CHECK_THROWS(Hdf5File::open(text.string()), Hdf5Error);
}

// Files are read on worker threads while the window reads others: two
// threads each opening and reading their own copy at once, many times,
// must neither crash nor mix up their pixels (the library is not
// thread-safe as distributions build it; Hdf5File serialises it).
void testThreads() {
    const fs::path a = writePlainFile(true);
    const fs::path b = tempDir() / "plain-copy.h5";
    fs::copy_file(a, b, fs::copy_options::overwrite_existing);
    std::atomic<int> failures{0};
    auto reader = [&](const fs::path& path) {
        for (int i = 0; i < 200; ++i) {
            try {
                auto file = io::openImageFile(path.string());
                const auto image = file->readImage(2);   // /entry/image: a[r, c] = 3 r + c
                if (at(image->image(), 2, 1) != 5) ++failures;
                (void)file->readHeader(0);
            } catch (const std::exception&) {
                ++failures;
            }
        }
    };
    std::thread t1(reader, a), t2(reader, b), t3(reader, a);
    t1.join();
    t2.join();
    t3.join();
    FV_CHECK(failures == 0);
}

} // namespace

int main() {
    test::run("plain HDF5 file", testPlainFile);
    test::run("MATLAB v7.3 MAT-file", testMatlabFile);
    test::run("old MAT-file and non-HDF5 files", testOldMatFileAndOthers);
    test::run("threads", testThreads);
    std::error_code ec;
    fs::remove_all(tempDir(), ec);
    return test::report();
}
