// Tables: FITS binary and ASCII tables (all column kinds: integers with
// TZERO/TNULL, logicals, bits, floats, complex, strings and string arrays,
// TDIM cells, variable-length arrays) and HDF5 compound and string datasets
// (nested members, array members, bool and other enums, complex, fixed and
// variable strings, multi-dimensional datasets), read in blocks of rows.
// Test files are written with CFITSIO and the HDF5 C API.

#include "testing.h"

#include "fv/core/Table.h"
#include "fv/core/io/FitsFile.h"
#include "fv/core/io/Hdf5File.h"
#include "fv/core/io/ImageFile.h"

#include <fitsio.h>
#include <hdf5.h>

#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace fv;

namespace {

fs::path tempDir() {
    static const fs::path dir = [] {
        std::random_device rd;
        fs::path d = fs::temp_directory_path() / ("fvoyager-table-test-" + std::to_string(rd()));
        fs::create_directories(d);
        return d;
    }();
    return dir;
}

template <typename T>
const std::vector<T>& values(const ColumnBlock& b) {
    return std::get<std::vector<T>>(b.values);
}

std::size_t column(TableReader& t, const std::string& name) {
    const auto c = t.findColumn(name);
    FV_CHECK(c.has_value());
    return c.value_or(0);
}

// --- FITS -------------------------------------------------------------------------

fs::path writeFitsTables() {
    const fs::path path = tempDir() / "tables.fits";
    fitsfile* f = nullptr;
    int status = 0;
    fits_create_file(&f, ("!" + path.string()).c_str(), &status);
    long noAxes[1] = {0};
    fits_create_img(f, 8, 0, noAxes, &status);   // empty primary

    const int rows = 5;
    const char* ttype[] = {"ID", "FLAG", "FLUX", "U16", "NAME", "VEC", "BITS", "CPLX", "NULLED", "VLA", "TAGS"};
    const char* tform[] = {"1J", "1L", "1E", "1U", "8A", "6D", "3X", "1C", "1J", "1PE(4)", "12A4"};
    const char* tunit[] = {"", "", "Jy", "", "", "m", "", "", "", "s", ""};
    fits_create_tbl(f, BINARY_TBL, rows, 11, const_cast<char**>(ttype), const_cast<char**>(tform),
                    const_cast<char**>(tunit), "CAT", &status);
    long dims[2] = {3, 2};
    fits_write_tdim(f, 6, 2, dims, &status);
    long tnull = -99;
    fits_update_key(f, TLONG, "TNULL9", &tnull, "null value", &status);
    fits_set_hdustruc(f, &status);   // re-read the column definitions (TDIM, TNULL)

    int ids[rows] = {1, 2, 3, 4, 5};
    fits_write_col(f, TINT, 1, 1, 1, rows, ids, &status);
    char flags[rows] = {1, 0, 1, 0, 1};
    fits_write_col(f, TLOGICAL, 2, 1, 1, rows, flags, &status);
    float flux[rows] = {1.5f, std::nanf(""), 3.25f, -4.0f, 1e10f};
    fits_write_col(f, TFLOAT, 3, 1, 1, rows, flux, &status);
    unsigned short u16[rows] = {0, 1, 32768, 65534, 65535};
    fits_write_col(f, TUSHORT, 4, 1, 1, rows, u16, &status);
    const char* names[rows] = {"alpha", "beta", "gamma", "", "epsilon"};
    fits_write_col_str(f, 5, 1, 1, rows, const_cast<char**>(names), &status);
    double vec[rows * 6];
    for (int i = 0; i < rows * 6; ++i) vec[i] = i;
    fits_write_col(f, TDOUBLE, 6, 1, 1, rows * 6, vec, &status);
    for (int r = 0; r < rows; ++r) {
        char bits[3] = {static_cast<char>(r & 1), 1, static_cast<char>((r >> 1) & 1)};
        fits_write_col_bit(f, 7, r + 1, 1, 3, bits, &status);
    }
    float cplx[2 * rows] = {1, 2, 3, -4, 0, 0, -1, 0.5f, 7, 8};
    fits_write_col(f, TCOMPLEX, 8, 1, 1, rows, cplx, &status);
    int nulled[rows] = {10, 20, -99, 40, -99};
    fits_write_col(f, TINT, 9, 1, 1, rows, nulled, &status);
    for (int r = 1; r < rows; ++r) {   // row 1: empty
        std::vector<float> v(static_cast<std::size_t>(r));
        for (int i = 0; i < r; ++i) v[static_cast<std::size_t>(i)] = static_cast<float>(10 * r + i);
        fits_write_col(f, TFLOAT, 10, r + 1, 1, r, v.data(), &status);
    }
    const char* tags[rows * 3] = {"a", "b", "c", "dd", "ee", "ff", "g", "", "i", "jjjj", "k", "l", "m", "n", "o"};
    fits_write_col_str(f, 11, 1, 1, rows * 3, const_cast<char**>(tags), &status);

    // An ASCII table.
    const char* atype[] = {"N", "X", "S"};
    const char* aform[] = {"I6", "F8.3", "A5"};
    fits_create_tbl(f, ASCII_TBL, 2, 3, const_cast<char**>(atype), const_cast<char**>(aform), nullptr, "ASC", &status);
    int n[2] = {7, -8};
    double x[2] = {1.25, -2.5};
    const char* s[2] = {"ab", "cde"};
    fits_write_col(f, TINT, 1, 1, 1, 2, n, &status);
    fits_write_col(f, TDOUBLE, 2, 1, 1, 2, x, &status);
    fits_write_col_str(f, 3, 1, 1, 2, const_cast<char**>(s), &status);

    // An image, so the file is not only tables.
    long axes[2] = {4, 3};
    fits_create_img(f, 16, 2, axes, &status);
    std::vector<short> pixels(12, 1);
    fits_write_img(f, TSHORT, 1, 12, pixels.data(), &status);

    fits_close_file(f, &status);
    FV_CHECK(status == 0);
    return path;
}

void testFitsBinaryTable() {
    const fs::path path = writeFitsTables();
    auto file = io::openImageFile(path.string());
    FV_CHECK(file->hdus().size() == 4);
    const io::ImageFileEntry& info = file->hdus()[1];
    FV_CHECK(info.kind == io::EntryKind::BinaryTable);
    FV_CHECK(info.isTable());
    FV_CHECK(info.tableRows == 5);
    FV_CHECK(info.tableColumns == 11);
    FV_CHECK(!file->hdus()[0].isTable());
    FV_CHECK(!file->hdus()[3].isTable());
    FV_CHECK(file->firstTableHdu() == 1);
    FV_CHECK(file->defaultImageHdu() == 3);
    FV_CHECK_THROWS(file->openTable(3), std::runtime_error);

    const auto table = file->openTable(1);
    FV_CHECK(table->rowCount() == 5);
    FV_CHECK(table->columns().size() == 11);
    FV_CHECK(table->firstRowNumber() == 1);
    FV_CHECK(table->title() == "tables.fits[1] CAT");
    const auto& cols = table->columns();

    // Integers, a block from the middle.
    const std::size_t id = column(*table, "id");   // case-insensitive lookup
    FV_CHECK(cols[id].type == ColumnType::Int);
    FV_CHECK(cols[id].isScalar());
    const ColumnBlock ids = table->read(id, 1, 3);
    FV_CHECK(ids.firstRow == 1);
    FV_CHECK(ids.rowCount() == 3);
    FV_CHECK((values<std::int64_t>(ids) == std::vector<std::int64_t>{2, 3, 4}));
    FV_CHECK(table->read(id, 3, 100).rowCount() == 2);   // clipped at the end
    FV_CHECK(table->read(id, 9, 2).rowCount() == 0);
    FV_CHECK((columnAsDoubles(*table, id) == std::vector<double>{1, 2, 3, 4, 5}));

    const std::size_t flag = column(*table, "FLAG");
    FV_CHECK(cols[flag].type == ColumnType::Bool);
    const ColumnBlock flags = table->read(flag, 0, 5);
    FV_CHECK((values<std::int64_t>(flags) == std::vector<std::int64_t>{1, 0, 1, 0, 1}));
    FV_CHECK(formatCell(cols[flag], flags, 0) == "T");
    FV_CHECK(formatCell(cols[flag], flags, 1) == "F");

    const std::size_t flux = column(*table, "FLUX");
    FV_CHECK(cols[flux].type == ColumnType::Float);
    FV_CHECK(cols[flux].unit == "Jy");
    FV_CHECK(cols[flux].typeName == "float32");
    const ColumnBlock fluxes = table->read(flux, 0, 5);
    FV_CHECK(values<double>(fluxes)[0] == 1.5);
    FV_CHECK(std::isnan(values<double>(fluxes)[1]));
    FV_CHECK(formatCell(cols[flux], fluxes, 1) == "nan");
    FV_CHECK(formatCell(cols[flux], fluxes, 4) == "1e+10");
    FV_CHECK(formatCell(cols[flux], fluxes, 2, 8, 3) == "3.25");

    const std::size_t u16 = column(*table, "U16");   // TZERO = 32768: unsigned
    FV_CHECK(cols[u16].type == ColumnType::UInt);
    FV_CHECK(cols[u16].typeName.rfind("uint16", 0) == 0);
    FV_CHECK((values<std::uint64_t>(table->read(u16, 0, 5)) == std::vector<std::uint64_t>{0, 1, 32768, 65534, 65535}));

    const std::size_t name = column(*table, "NAME");
    FV_CHECK(cols[name].type == ColumnType::String);
    FV_CHECK(cols[name].isScalar());
    const ColumnBlock names = table->read(name, 0, 5);
    FV_CHECK((values<std::string>(names) == std::vector<std::string>{"alpha", "beta", "gamma", "", "epsilon"}));
    FV_CHECK(formatCell(cols[name], names, 2) == "gamma");

    const std::size_t vec = column(*table, "VEC");
    FV_CHECK((cols[vec].cellShape == std::vector<std::size_t>{3, 2}));
    FV_CHECK(cols[vec].cellSize() == 6);
    FV_CHECK(cols[vec].unit == "m");
    const ColumnBlock vecs = table->read(vec, 2, 2);
    FV_CHECK(vecs.elementCount() == 12);
    FV_CHECK(values<double>(vecs)[0] == 12.0);
    FV_CHECK(vecs.offsets[1] == 6);
    FV_CHECK(formatCell(cols[vec], vecs, 0, 3) == "[12, 13, 14, …]");
    FV_CHECK(formatCell(cols[vec], vecs, 1, 0) == "[18, 19, 20, 21, 22, 23]");
    FV_CHECK_THROWS(columnAsDoubles(*table, vec), std::invalid_argument);

    const std::size_t bits = column(*table, "BITS");
    FV_CHECK(cols[bits].type == ColumnType::Bool);
    FV_CHECK(cols[bits].typeName == "bit");
    FV_CHECK((cols[bits].cellShape == std::vector<std::size_t>{3}));
    const ColumnBlock bitBlock = table->read(bits, 2, 2);   // rows 2 and 3
    FV_CHECK((values<std::int64_t>(bitBlock) == std::vector<std::int64_t>{0, 1, 1, 1, 1, 1}));
    FV_CHECK(formatCell(cols[bits], bitBlock, 1) == "[T, T, T]");

    const std::size_t cplx = column(*table, "CPLX");
    FV_CHECK(cols[cplx].type == ColumnType::Complex);
    const ColumnBlock cplxs = table->read(cplx, 0, 5);
    FV_CHECK(values<std::complex<double>>(cplxs)[1] == std::complex<double>(3, -4));
    FV_CHECK(formatCell(cols[cplx], cplxs, 1) == "3-4j");
    FV_CHECK(formatCell(cols[cplx], cplxs, 0) == "1+2j");
    FV_CHECK_NEAR(cplxs.number(1), 5.0, 1e-12);

    const std::size_t nulled = column(*table, "NULLED");
    FV_CHECK(cols[nulled].nullValue == std::int64_t{-99});
    const ColumnBlock nulls = table->read(nulled, 0, 5);
    FV_CHECK(!nulls.isNull(0));
    FV_CHECK(nulls.isNull(2));
    FV_CHECK(nulls.isNull(4));
    FV_CHECK(formatCell(cols[nulled], nulls, 2) == "null");
    FV_CHECK(formatCell(cols[nulled], nulls, 3) == "40");
    FV_CHECK(std::isnan(nulls.number(2)));
    const std::vector<double> nulledValues = columnAsDoubles(*table, nulled);
    FV_CHECK(nulledValues[1] == 20.0);
    FV_CHECK(std::isnan(nulledValues[2]));

    const std::size_t vla = column(*table, "VLA");
    FV_CHECK(cols[vla].variableLength);
    FV_CHECK(cols[vla].unit == "s");
    const ColumnBlock vlas = table->read(vla, 0, 5);
    FV_CHECK((vlas.offsets == std::vector<std::size_t>{0, 0, 1, 3, 6, 10}));
    FV_CHECK(values<double>(vlas)[1] == 20.0);
    FV_CHECK(formatCell(cols[vla], vlas, 0) == "[]");
    FV_CHECK(formatCell(cols[vla], vlas, 2) == "[20, 21]");
    FV_CHECK(formatCell(cols[vla], vlas, 3) == "[30, 31, 32]");
    const ColumnBlock oneVla = table->read(vla, 4, 1);
    FV_CHECK((oneVla.offsets == std::vector<std::size_t>{0, 4}));
    FV_CHECK(values<double>(oneVla)[3] == 43.0);

    const std::size_t tags = column(*table, "TAGS");
    FV_CHECK(cols[tags].type == ColumnType::String);
    FV_CHECK((cols[tags].cellShape == std::vector<std::size_t>{3}));
    const ColumnBlock tagBlock = table->read(tags, 1, 2);
    FV_CHECK((values<std::string>(tagBlock) == std::vector<std::string>{"dd", "ee", "ff", "g", "", "i"}));
    FV_CHECK(formatCell(cols[tags], tagBlock, 0) == "['dd', 'ee', 'ff']");

    // The reader keeps its own handle: still usable once the file is closed.
    auto kept = file->openTable(1);
    file.reset();
    FV_CHECK(values<std::int64_t>(kept->read(0, 4, 1))[0] == 5);
}

void testFitsAsciiTable() {
    const fs::path path = writeFitsTables();
    const io::FitsFile file = io::FitsFile::open(path.string());
    const io::ImageFileEntry& info = file.hdus()[2];
    FV_CHECK(info.kind == io::EntryKind::AsciiTable);
    FV_CHECK(info.tableRows == 2);
    FV_CHECK(info.tableColumns == 3);
    const auto table = file.openTable(2);
    const auto& cols = table->columns();
    FV_CHECK(cols[0].type == ColumnType::Int);
    FV_CHECK(cols[1].type == ColumnType::Float);
    FV_CHECK(cols[2].type == ColumnType::String);
    FV_CHECK((values<std::int64_t>(table->read(0, 0, 2)) == std::vector<std::int64_t>{7, -8}));
    FV_CHECK((values<double>(table->read(1, 0, 2)) == std::vector<double>{1.25, -2.5}));
    FV_CHECK((values<std::string>(table->read(2, 0, 2)) == std::vector<std::string>{"ab", "cde"}));
}

// --- HDF5 -------------------------------------------------------------------------

struct Nested {
    std::int16_t a;
    std::uint8_t b;
};
struct Cplx {
    double r, i;
};
struct Record {
    std::int32_t id;
    double x;
    char name[8];
    std::int8_t flag;
    float pos[3];
    Nested nested;
    Cplx c;
    const char* label;
    std::int8_t colour;
};

fs::path writeHdf5Tables() {
    const fs::path path = tempDir() / "tables.h5";
    const hid_t file = H5Fcreate(path.string().c_str(), H5F_ACC_TRUNC, H5P_DEFAULT, H5P_DEFAULT);
    FV_CHECK(file >= 0);

    const hid_t name8 = H5Tcopy(H5T_C_S1);
    H5Tset_size(name8, 8);
    H5Tset_strpad(name8, H5T_STR_NULLPAD);
    const hid_t vstr = H5Tcopy(H5T_C_S1);
    H5Tset_size(vstr, H5T_VARIABLE);
    H5Tset_cset(vstr, H5T_CSET_UTF8);
    const hid_t boolean = H5Tenum_create(H5T_NATIVE_INT8);
    std::int8_t v = 0;
    H5Tenum_insert(boolean, "FALSE", &v);
    v = 1;
    H5Tenum_insert(boolean, "TRUE", &v);
    const hid_t colour = H5Tenum_create(H5T_NATIVE_INT8);
    v = 0;
    H5Tenum_insert(colour, "RED", &v);
    v = 1;
    H5Tenum_insert(colour, "GREEN", &v);
    const hsize_t three = 3;
    const hid_t pos = H5Tarray_create2(H5T_NATIVE_FLOAT, 1, &three);
    const hid_t nested = H5Tcreate(H5T_COMPOUND, sizeof(Nested));
    H5Tinsert(nested, "a", HOFFSET(Nested, a), H5T_NATIVE_INT16);
    H5Tinsert(nested, "b", HOFFSET(Nested, b), H5T_NATIVE_UINT8);
    const hid_t cplx = H5Tcreate(H5T_COMPOUND, sizeof(Cplx));
    H5Tinsert(cplx, "r", HOFFSET(Cplx, r), H5T_NATIVE_DOUBLE);
    H5Tinsert(cplx, "i", HOFFSET(Cplx, i), H5T_NATIVE_DOUBLE);

    const hid_t record = H5Tcreate(H5T_COMPOUND, sizeof(Record));
    H5Tinsert(record, "id", HOFFSET(Record, id), H5T_NATIVE_INT32);
    H5Tinsert(record, "x", HOFFSET(Record, x), H5T_NATIVE_DOUBLE);
    H5Tinsert(record, "name", HOFFSET(Record, name), name8);
    H5Tinsert(record, "flag", HOFFSET(Record, flag), boolean);
    H5Tinsert(record, "pos", HOFFSET(Record, pos), pos);
    H5Tinsert(record, "nested", HOFFSET(Record, nested), nested);
    H5Tinsert(record, "c", HOFFSET(Record, c), cplx);
    H5Tinsert(record, "label", HOFFSET(Record, label), vstr);
    H5Tinsert(record, "colour", HOFFSET(Record, colour), colour);

    std::vector<Record> rows(4);
    const char* labels[4] = {"one", "two", "", "four"};
    for (int r = 0; r < 4; ++r) {
        Record& rec = rows[static_cast<std::size_t>(r)];
        rec = {};
        rec.id = 100 + r;
        rec.x = 0.5 * r;
        std::snprintf(rec.name, sizeof rec.name, "src%d", r);
        rec.flag = static_cast<std::int8_t>(r % 2);
        for (int k = 0; k < 3; ++k) rec.pos[k] = static_cast<float>(r * 10 + k);
        rec.nested = {static_cast<std::int16_t>(-r), static_cast<std::uint8_t>(200 + r)};
        rec.c = {static_cast<double>(r), -static_cast<double>(r)};
        rec.label = labels[r];
        rec.colour = static_cast<std::int8_t>(r == 2 ? 1 : 0);
    }
    hsize_t n = rows.size();
    hid_t space = H5Screate_simple(1, &n, nullptr);
    hid_t d = H5Dcreate2(file, "catalog", record, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    FV_CHECK(H5Dwrite(d, record, H5S_ALL, H5S_ALL, H5P_DEFAULT, rows.data()) >= 0);
    H5Dclose(d);
    H5Sclose(space);

    // A 2 x 3 compound dataset: six rows in C order.
    const hid_t cell = H5Tcreate(H5T_COMPOUND, sizeof(std::int32_t));
    H5Tinsert(cell, "v", 0, H5T_NATIVE_INT32);
    hsize_t dims[2] = {2, 3};
    std::int32_t grid[6] = {0, 1, 2, 10, 11, 12};
    space = H5Screate_simple(2, dims, nullptr);
    H5Gclose(H5Gcreate2(file, "g", H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT));
    d = H5Dcreate2(file, "g/grid", cell, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    FV_CHECK(H5Dwrite(d, cell, H5S_ALL, H5S_ALL, H5P_DEFAULT, grid) >= 0);
    H5Dclose(d);
    H5Sclose(space);

    // A 1-D string dataset and a numeric one (an image, not a table).
    const char* words[3] = {"red", "green", "blue"};
    n = 3;
    space = H5Screate_simple(1, &n, nullptr);
    d = H5Dcreate2(file, "words", vstr, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    FV_CHECK(H5Dwrite(d, vstr, H5S_ALL, H5S_ALL, H5P_DEFAULT, words) >= 0);
    H5Dclose(d);
    double numbers[3] = {1, 2, 3};
    d = H5Dcreate2(file, "numbers", H5T_NATIVE_DOUBLE, space, H5P_DEFAULT, H5P_DEFAULT, H5P_DEFAULT);
    FV_CHECK(H5Dwrite(d, H5T_NATIVE_DOUBLE, H5S_ALL, H5S_ALL, H5P_DEFAULT, numbers) >= 0);
    H5Dclose(d);
    H5Sclose(space);

    for (hid_t t : {name8, vstr, boolean, colour, pos, nested, cplx, record, cell}) H5Tclose(t);
    H5Fclose(file);
    return path;
}

const io::ImageFileEntry* entry(const io::ImageFile& file, const std::string& path) {
    for (const io::ImageFileEntry& e : file.hdus())
        if (e.extName == path) return &e;
    return nullptr;
}

void testHdf5Compound() {
    const fs::path path = writeHdf5Tables();
    auto file = io::openImageFile(path.string());
    const io::ImageFileEntry* e = entry(*file, "/catalog");
    FV_CHECK(e != nullptr);
    if (!e) return;
    FV_CHECK(e->isTable());
    FV_CHECK(!e->hasImageData());
    FV_CHECK(e->kindName == "table");
    FV_CHECK(e->tableRows == 4);
    FV_CHECK(e->tableColumns == 10);   // nested.a and nested.b are two

    auto table = file->openTable(e->index);
    FV_CHECK(table->title() == "tables.h5:/catalog");
    FV_CHECK(table->firstRowNumber() == 0);
    FV_CHECK(table->rowCount() == 4);
    const auto& cols = table->columns();
    std::vector<std::string> names;
    for (const TableColumn& c : cols) names.push_back(c.name);
    FV_CHECK((names == std::vector<std::string>{"id", "x", "name", "flag", "pos", "nested.a", "nested.b", "c", "label",
                                                "colour"}));

    FV_CHECK(cols[0].type == ColumnType::Int);
    FV_CHECK((values<std::int64_t>(table->read(0, 1, 2)) == std::vector<std::int64_t>{101, 102}));
    FV_CHECK(cols[1].type == ColumnType::Float);
    FV_CHECK((values<double>(table->read(1, 0, 4)) == std::vector<double>{0, 0.5, 1, 1.5}));
    FV_CHECK(cols[2].type == ColumnType::String);
    FV_CHECK((values<std::string>(table->read(2, 2, 5)) == std::vector<std::string>{"src2", "src3"}));
    FV_CHECK(cols[3].type == ColumnType::Bool);
    FV_CHECK((values<std::int64_t>(table->read(3, 0, 4)) == std::vector<std::int64_t>{0, 1, 0, 1}));
    FV_CHECK(cols[4].type == ColumnType::Float);
    FV_CHECK((cols[4].cellShape == std::vector<std::size_t>{3}));
    const ColumnBlock pos = table->read(4, 2, 2);
    FV_CHECK((values<double>(pos) == std::vector<double>{20, 21, 22, 30, 31, 32}));
    FV_CHECK(formatCell(cols[4], pos, 1) == "[30, 31, 32]");
    FV_CHECK(cols[5].type == ColumnType::Int);
    FV_CHECK((values<std::int64_t>(table->read(5, 0, 4)) == std::vector<std::int64_t>{0, -1, -2, -3}));
    FV_CHECK(cols[6].type == ColumnType::UInt);
    FV_CHECK((values<std::uint64_t>(table->read(6, 3, 1)) == std::vector<std::uint64_t>{203}));
    FV_CHECK(cols[7].type == ColumnType::Complex);
    FV_CHECK(values<std::complex<double>>(table->read(7, 3, 1))[0] == std::complex<double>(3, -3));
    FV_CHECK(cols[8].type == ColumnType::String);
    FV_CHECK((values<std::string>(table->read(8, 0, 4)) == std::vector<std::string>{"one", "two", "", "four"}));
    FV_CHECK(cols[9].type == ColumnType::String);   // enum: by name
    FV_CHECK((values<std::string>(table->read(9, 1, 2)) == std::vector<std::string>{"RED", "GREEN"}));
    FV_CHECK((columnAsDoubles(*table, 0) == std::vector<double>{100, 101, 102, 103}));

    // Reading again, in any order, gives the same (variable-length strings
    // are reclaimed after each read).
    for (int pass = 0; pass < 3; ++pass)
        for (std::size_t c = cols.size(); c-- > 0;) {
            const ColumnBlock again = table->read(c, 0, 10);
            FV_CHECK(again.rowCount() == 4);
        }
    FV_CHECK((values<std::string>(table->read(8, 1, 2)) == std::vector<std::string>{"two", ""}));

    // Two readers of one dataset, the first closed: the second still reads
    // variable-length strings (HDF5 shares dataset state between opens).
    table.reset();
    {
        auto first = file->openTable(e->index);
        auto second = file->openTable(e->index);
        const std::size_t columns = second->columns().size();
        for (std::size_t c = 0; c < columns; ++c) second->read(c, 0, 256);   // while the first is open
        first.reset();
        for (std::size_t c = 0; c < columns; ++c) second->read(c, 0, 65536);
        FV_CHECK(values<std::string>(second->read(8, 3, 1))[0] == "four");
        file.reset();   // and after the file is closed
        FV_CHECK(values<std::string>(second->read(8, 0, 4))[1] == "two");
        FV_CHECK(values<std::int64_t>(second->read(0, 0, 1))[0] == 100);
    }
}

void testHdf5OtherTables() {
    const fs::path path = writeHdf5Tables();
    const io::Hdf5File file = io::Hdf5File::open(path.string());

    const io::ImageFileEntry* grid = entry(file, "/g/grid");
    FV_CHECK(grid && grid->isTable() && grid->tableRows == 6 && grid->tableColumns == 1);
    if (grid) {
        const auto table = file.openTable(grid->index);
        FV_CHECK((values<std::int64_t>(table->read(0, 2, 3)) == std::vector<std::int64_t>{2, 10, 11}));
    }

    const io::ImageFileEntry* words = entry(file, "/words");
    FV_CHECK(words && words->isTable() && words->tableRows == 3);
    if (words) {
        const auto table = file.openTable(words->index);
        FV_CHECK(table->columns().size() == 1);
        FV_CHECK(table->columns()[0].name == "words");
        FV_CHECK((values<std::string>(table->read(0, 0, 3)) == std::vector<std::string>{"red", "green", "blue"}));
    }

    const io::ImageFileEntry* numbers = entry(file, "/numbers");
    FV_CHECK(numbers && !numbers->isTable() && numbers->hasImageData());
    if (numbers) FV_CHECK_THROWS(file.openTable(numbers->index), io::Hdf5Error);
}

} // namespace

int main() {
    fv::test::run("FITS binary table", testFitsBinaryTable);
    fv::test::run("FITS ASCII table", testFitsAsciiTable);
    fv::test::run("HDF5 compound table", testHdf5Compound);
    fv::test::run("HDF5 grid and string tables", testHdf5OtherTables);
    std::error_code ec;
    fs::remove_all(tempDir(), ec);
    return fv::test::report();
}
