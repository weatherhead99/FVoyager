// FITS ASCII and binary tables as fv::TableReader (FitsFile::openTable).

#include "fv/core/io/FitsFile.h"

#include "FitsCommon.h"

#include <fitsio.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace fv::io {

namespace {

using detail::check;
using detail::trim;

/// How a column is read.
enum class Read { Int, UInt, Double, Complex, Logical, Bit, String };

struct ColumnInfo {
    int number = 0;             ///< 1-based
    Read read = Read::Double;
    LONGLONG repeat = 1;        ///< elements per row (strings: characters)
    LONGLONG width = 1;         ///< strings: characters per string
    LONGLONG perRow = 1;        ///< values per row (strings: strings)
    bool variable = false;
};

std::string typeName(int code, LONGLONG width) {
    switch (code) {
    case TBIT: return "bit";
    case TBYTE: return "uint8";
    case TSBYTE: return "int8";
    case TLOGICAL: return "logical";
    case TSTRING: return "string[" + std::to_string(width) + "]";
    case TSHORT: return "int16";
    case TUSHORT: return "uint16";
    case TINT:
    case TLONG: return "int32";
    case TUINT:
    case TULONG: return "uint32";
    case TLONGLONG: return "int64";
#ifdef TULONGLONG
    case TULONGLONG: return "uint64";
#endif
    case TFLOAT: return "float32";
    case TDOUBLE: return "float64";
    case TCOMPLEX: return "complex64";
    case TDBLCOMPLEX: return "complex128";
    default: return "type " + std::to_string(code);
    }
}

std::optional<std::string> readKey(fitsfile* fptr, const std::string& key, int& status) {
    char value[FLEN_VALUE] = {};
    fits_read_key(fptr, TSTRING, key.c_str(), value, nullptr, &status);
    if (status == KEY_NO_EXIST) {
        status = 0;
        fits_clear_errmsg();
        return std::nullopt;
    }
    return trim(value);
}

class FitsTableReader final : public TableReader {
public:
    FitsTableReader(const std::string& path, int hdu, const ImageFileEntry& info) : path_(path), hdu_(hdu) {
        const detail::LibraryGuard guard;
        int status = 0;
        fits_open_file(&fptr_, path.c_str(), READONLY, &status);
        check(status, "opening " + path);
        int type = 0;
        fits_movabs_hdu(fptr_, hdu + 1, &type, &status);
        check(status, "moving to HDU " + std::to_string(hdu));
        if (type != ASCII_TBL && type != BINARY_TBL)
            throw FitsError("HDU " + std::to_string(hdu) + " of " + path + " is not a table", NOT_TABLE);
        LONGLONG rows = 0;
        fits_get_num_rowsll(fptr_, &rows, &status);
        int count = 0;
        fits_get_num_cols(fptr_, &count, &status);
        check(status, "reading table size of HDU " + std::to_string(hdu));
        rows_ = static_cast<std::uint64_t>(std::max<LONGLONG>(rows, 0));

        std::string name = path;
        if (const auto slash = name.find_last_of("/\\"); slash != std::string::npos) name = name.substr(slash + 1);
        title_ = name + "[" + std::to_string(hdu) + "]" + (info.extName.empty() ? "" : " " + info.extName);

        for (int c = 1; c <= count; ++c) addColumn(c);
    }

    ~FitsTableReader() override {
        if (fptr_) {
            const detail::LibraryGuard guard;
            int status = 0;
            fits_close_file(fptr_, &status);
        }
    }

    FitsTableReader(const FitsTableReader&) = delete;
    FitsTableReader& operator=(const FitsTableReader&) = delete;

    std::string title() const override { return title_; }
    const std::vector<TableColumn>& columns() const override { return columns_; }
    std::uint64_t rowCount() const override { return rows_; }
    int firstRowNumber() const override { return 1; }

    ColumnBlock read(std::size_t column, std::uint64_t first, std::uint64_t count) override {
        const detail::LibraryGuard guard;
        if (column >= columns_.size()) throw FitsError("no column " + std::to_string(column) + " in " + title_, BAD_COL_NUM);
        const TableColumn& col = columns_[column];
        const ColumnInfo& ci = info_[column];
        ColumnBlock block;
        block.firstRow = first;
        first = std::min(first, rows_);
        count = std::min(count, rows_ - first);
        block.offsets.reserve(static_cast<std::size_t>(count) + 1);
        block.offsets.push_back(0);
        start(col, block);
        if (col.type == ColumnType::Other) {   // nothing readable: empty cells
            block.offsets.resize(static_cast<std::size_t>(count) + 1, 0);
            return block;
        }
        if (count == 0) return block;

        const std::string context = "reading column " + col.name + " of " + title_;
        if (ci.variable) {
            for (std::uint64_t r = 0; r < count; ++r) {
                const auto row = static_cast<LONGLONG>(first + r + 1);
                LONGLONG length = 0, offset = 0;
                int status = 0;
                fits_read_descriptll(fptr_, ci.number, row, &length, &offset, &status);
                check(status, context);
                if (ci.read == Read::String) {   // one string of `length` characters
                    if (length > 0) readStrings(ci, row, 1, length, block, context);
                    else std::get<std::vector<std::string>>(block.values).emplace_back();
                } else if (length > 0) {
                    readElements(ci, row, length, block, context);
                }
                block.offsets.push_back(elementCount(block));
            }
        } else if (ci.read == Read::Bit) {
            // fits_read_col_bit reads within one row.
            for (std::uint64_t r = 0; r < count; ++r) {
                readElements(ci, static_cast<LONGLONG>(first + r + 1), ci.perRow, block, context);
                block.offsets.push_back(elementCount(block));
            }
        } else {
            // Fixed-size cells: one call, CFITSIO continues across rows.
            const auto n = static_cast<LONGLONG>(count) * ci.perRow;
            if (ci.read == Read::String) readStrings(ci, static_cast<LONGLONG>(first + 1), n, ci.width, block, context);
            else if (n > 0) readElements(ci, static_cast<LONGLONG>(first + 1), n, block, context);
            for (std::uint64_t r = 1; r <= count; ++r)
                block.offsets.push_back(static_cast<std::size_t>(r * static_cast<std::uint64_t>(ci.perRow)));
        }
        return block;
    }

private:
    void addColumn(int c) {
        int status = 0;
        int code = 0, eqCode = 0;
        LONGLONG repeat = 0, width = 0;
        fits_get_coltypell(fptr_, c, &code, &repeat, &width, &status);
        fits_get_eqcoltypell(fptr_, c, &eqCode, nullptr, nullptr, &status);
        check(status, "reading the type of column " + std::to_string(c) + " of " + title_);

        const std::string n = std::to_string(c);
        TableColumn col;
        col.name = readKey(fptr_, "TTYPE" + n, status).value_or("");
        if (col.name.empty()) col.name = "col" + n;
        col.unit = readKey(fptr_, "TUNIT" + n, status).value_or("");
        const std::string form = readKey(fptr_, "TFORM" + n, status).value_or("");
        col.description = "TFORM" + n + " = " + form;
        if (auto disp = readKey(fptr_, "TDISP" + n, status)) col.description += ", TDISP" + n + " = " + *disp;
        if (auto comment = readKey(fptr_, "TCOMM" + n, status)) col.description += "\n" + *comment;
        check(status, "reading the keywords of column " + n + " of " + title_);

        ColumnInfo ci;
        ci.number = c;
        ci.variable = code < 0;
        code = std::abs(code);
        eqCode = std::abs(eqCode);
        ci.repeat = std::max<LONGLONG>(repeat, ci.variable ? 0 : 1);
        ci.width = std::max<LONGLONG>(width, 1);
        col.variableLength = ci.variable;
        col.typeName = typeName(eqCode, ci.width);
        if (eqCode != code) col.typeName += " (stored as " + typeName(code, ci.width) + ")";

        switch (eqCode) {
        case TSTRING:
            col.type = ColumnType::String;
            ci.read = Read::String;
            // rAw: repeat/w strings of w characters; ASCII tables: repeat 1.
            ci.perRow = ci.variable ? 1 : std::max<LONGLONG>(ci.repeat / ci.width, 1);
            if (ci.variable) col.typeName = "string (variable length)";
            break;
        case TLOGICAL:
            col.type = ColumnType::Bool;
            ci.read = Read::Logical;
            break;
        case TBIT:
            col.type = ColumnType::Bool;
            ci.read = Read::Bit;
            break;
        case TBYTE:
        case TUSHORT:
        case TUINT:
        case TULONG:
#ifdef TULONGLONG
        case TULONGLONG:
#endif
            col.type = ColumnType::UInt;
            ci.read = Read::UInt;
            break;
        case TSBYTE:
        case TSHORT:
        case TINT:
        case TLONG:
        case TLONGLONG:
            col.type = ColumnType::Int;
            ci.read = Read::Int;
            break;
        case TCOMPLEX:
        case TDBLCOMPLEX:
            col.type = ColumnType::Complex;
            ci.read = Read::Complex;
            break;
        case TFLOAT:
        case TDOUBLE:
            col.type = ColumnType::Float;
            ci.read = Read::Double;
            break;
        default:
            col.type = ColumnType::Other;
            ci.read = Read::String;
            break;
        }
        if (ci.read != Read::String) ci.perRow = ci.variable ? 0 : ci.repeat;

        // TNULLn: raw stored value marking nulls in integer columns.
        if (col.type == ColumnType::Int || col.type == ColumnType::UInt) {
            long long tnull = 0;
            fits_read_key(fptr_, TLONGLONG, ("TNULL" + n).c_str(), &tnull, nullptr, &status);
            if (status == 0) col.nullValue = tnull;
            status = 0;
            fits_clear_errmsg();
        }

        // Cell shape: TDIMn if given, else the repeat count.
        if (!ci.variable) {
            const bool string = ci.read == Read::String;
            if (string ? ci.perRow > 1 : ci.repeat > 1) {
                int naxis = 0;
                LONGLONG naxes[16] = {};
                fits_read_tdimll(fptr_, c, 16, &naxis, naxes, &status);
                std::vector<std::size_t> shape;
                if (status == 0)
                    for (int i = string ? 1 : 0; i < naxis; ++i) shape.push_back(static_cast<std::size_t>(naxes[i]));
                status = 0;
                fits_clear_errmsg();
                std::size_t total = 1;
                for (std::size_t d : shape) total *= d;
                if (shape.empty() || total != static_cast<std::size_t>(ci.perRow))
                    shape = {static_cast<std::size_t>(ci.perRow)};
                col.cellShape = std::move(shape);
            }
        }
        columns_.push_back(std::move(col));
        info_.push_back(ci);
    }

    static void start(const TableColumn& col, ColumnBlock& block) {
        switch (col.type) {
        case ColumnType::Bool:
        case ColumnType::Int: block.values = std::vector<std::int64_t>{}; break;
        case ColumnType::UInt: block.values = std::vector<std::uint64_t>{}; break;
        case ColumnType::Float: block.values = std::vector<double>{}; break;
        case ColumnType::Complex: block.values = std::vector<std::complex<double>>{}; break;
        case ColumnType::String:
        case ColumnType::Other: block.values = std::vector<std::string>{}; break;
        }
    }

    static std::size_t elementCount(const ColumnBlock& block) {
        return std::visit([](const auto& v) { return v.size(); }, block.values);
    }

    /// Records null flags for `n` values just appended, from CFITSIO's array.
    static void appendNulls(ColumnBlock& block, std::size_t before, const std::vector<char>& flags, bool any) {
        if (!any && block.null.empty()) return;
        block.null.resize(before, false);
        for (char f : flags) block.null.push_back(f != 0);
    }

    /// Reads `n` numeric or logical elements starting at element 1 of `row`
    /// (1-based), continuing into later rows for fixed-size cells.
    void readElements(const ColumnInfo& ci, LONGLONG row, LONGLONG n, ColumnBlock& block, const std::string& context) {
        int status = 0;
        int anyNull = 0;
        const auto count = static_cast<std::size_t>(n);
        const std::size_t before = elementCount(block);
        std::vector<char> nulls(count, 0);
        switch (ci.read) {
        case Read::Int: {
            std::vector<LONGLONG> buffer(count);
            fits_read_colnull(fptr_, TLONGLONG, ci.number, row, 1, n, buffer.data(), nulls.data(), &anyNull, &status);
            check(status, context);
            auto& out = std::get<std::vector<std::int64_t>>(block.values);
            out.insert(out.end(), buffer.begin(), buffer.end());
            appendNulls(block, before, nulls, anyNull != 0);
            break;
        }
        case Read::UInt: {
            std::vector<ULONGLONG> buffer(count);
            fits_read_colnull(fptr_, TULONGLONG, ci.number, row, 1, n, buffer.data(), nulls.data(), &anyNull, &status);
            check(status, context);
            auto& out = std::get<std::vector<std::uint64_t>>(block.values);
            out.insert(out.end(), buffer.begin(), buffer.end());
            appendNulls(block, before, nulls, anyNull != 0);
            break;
        }
        case Read::Double: {
            std::vector<double> buffer(count);
            double nan = std::numeric_limits<double>::quiet_NaN();
            fits_read_col(fptr_, TDOUBLE, ci.number, row, 1, n, &nan, buffer.data(), &anyNull, &status);
            check(status, context);
            auto& out = std::get<std::vector<double>>(block.values);
            out.insert(out.end(), buffer.begin(), buffer.end());
            break;
        }
        case Read::Complex: {
            std::vector<double> buffer(2 * count);
            double nan = std::numeric_limits<double>::quiet_NaN();
            fits_read_col(fptr_, TDBLCOMPLEX, ci.number, row, 1, n, &nan, buffer.data(), &anyNull, &status);
            check(status, context);
            auto& out = std::get<std::vector<std::complex<double>>>(block.values);
            for (std::size_t i = 0; i < count; ++i) out.emplace_back(buffer[2 * i], buffer[2 * i + 1]);
            break;
        }
        case Read::Logical: {
            std::vector<char> buffer(count, 0);
            fits_read_colnull(fptr_, TLOGICAL, ci.number, row, 1, n, buffer.data(), nulls.data(), &anyNull, &status);
            check(status, context);
            auto& out = std::get<std::vector<std::int64_t>>(block.values);
            for (char b : buffer) out.push_back(b ? 1 : 0);
            appendNulls(block, before, nulls, anyNull != 0);
            break;
        }
        case Read::Bit: {
            std::vector<char> buffer(count, 0);
            fits_read_col_bit(fptr_, ci.number, row, 1, n, buffer.data(), &status);
            check(status, context);
            auto& out = std::get<std::vector<std::int64_t>>(block.values);
            for (char b : buffer) out.push_back(b ? 1 : 0);
            break;
        }
        case Read::String: break;   // readStrings
        }
    }

    /// Reads `n` strings of up to `width` characters from element 1 of `row`.
    void readStrings(const ColumnInfo& ci, LONGLONG row, LONGLONG n, LONGLONG width, ColumnBlock& block,
                     const std::string& context) {
        const auto count = static_cast<std::size_t>(n);
        const auto w = static_cast<std::size_t>(width);
        std::vector<char> storage(count * (w + 1), '\0');
        std::vector<char*> pointers(count);
        for (std::size_t i = 0; i < count; ++i) pointers[i] = storage.data() + i * (w + 1);
        int status = 0;
        int anyNull = 0;
        char empty[] = "";
        fits_read_col_str(fptr_, ci.number, row, 1, n, empty, pointers.data(), &anyNull, &status);
        check(status, context);
        auto& out = std::get<std::vector<std::string>>(block.values);
        for (char* p : pointers) {
            std::string s(p);
            s.erase(s.find_last_not_of(' ') + 1);
            out.push_back(std::move(s));
        }
    }

    fitsfile* fptr_ = nullptr;
    std::string path_;
    int hdu_ = 0;
    std::string title_;
    std::uint64_t rows_ = 0;
    std::vector<TableColumn> columns_;
    std::vector<ColumnInfo> info_;
};

} // namespace

std::unique_ptr<TableReader> FitsFile::openTable(int hdu) const {
    if (hdu < 0 || hdu >= static_cast<int>(hdus().size()))
        throw FitsError("HDU " + std::to_string(hdu) + " does not exist in " + path(), BAD_HDU_NUM);
    const ImageFileEntry& info = hdus()[static_cast<std::size_t>(hdu)];
    if (!info.isTable()) throw FitsError("HDU " + std::to_string(hdu) + " of " + path() + " is not a table", NOT_TABLE);
    return std::make_unique<FitsTableReader>(path(), hdu, info);
}

} // namespace fv::io
