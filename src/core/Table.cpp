#include "fv/core/Table.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace fv {

std::size_t TableColumn::cellSize() const {
    std::size_t n = 1;
    for (std::size_t d : cellShape) n *= d;
    return n;
}

double ColumnBlock::number(std::size_t element) const {
    constexpr double nan = std::numeric_limits<double>::quiet_NaN();
    if (isNull(element)) return nan;
    return std::visit(
        [&](const auto& v) -> double {
            using T = typename std::decay_t<decltype(v)>::value_type;
            if (element >= v.size()) return nan;
            if constexpr (std::is_same_v<T, std::string>) return nan;
            else if constexpr (std::is_same_v<T, std::complex<double>>) return std::abs(v[element]);
            else return static_cast<double>(v[element]);
        },
        values);
}

TableReader::~TableReader() = default;

std::optional<std::size_t> TableReader::findColumn(const std::string& name) const {
    const auto& cols = columns();
    for (std::size_t i = 0; i < cols.size(); ++i)
        if (cols[i].name == name) return i;
    auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    };
    const std::string wanted = lower(name);
    for (std::size_t i = 0; i < cols.size(); ++i)
        if (lower(cols[i].name) == wanted) return i;
    return std::nullopt;
}

namespace {

std::string formatDouble(double v, int precision) {
    if (std::isnan(v)) return "nan";
    if (std::isinf(v)) return v > 0 ? "inf" : "-inf";
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out.precision(precision);
    out << v;
    return out.str();
}

std::string formatElement(const TableColumn& column, const ColumnBlock& block, std::size_t element, int precision) {
    if (block.isNull(element)) return "null";
    return std::visit(
        [&](const auto& v) -> std::string {
            using T = typename std::decay_t<decltype(v)>::value_type;
            if (element >= v.size()) return {};
            if constexpr (std::is_same_v<T, std::string>) {
                return v[element];
            } else if constexpr (std::is_same_v<T, std::complex<double>>) {
                const std::complex<double> c = v[element];
                std::string im = formatDouble(c.imag(), precision);
                if (im.front() != '-') im = "+" + im;
                return formatDouble(c.real(), precision) + im + "j";
            } else if constexpr (std::is_same_v<T, double>) {
                return formatDouble(v[element], precision);
            } else {
                if (column.type == ColumnType::Bool) return v[element] ? "T" : "F";
                return std::to_string(v[element]);
            }
        },
        block.values);
}

} // namespace

std::string formatCell(const TableColumn& column, const ColumnBlock& block, std::size_t row, std::size_t maxElements,
                       int precision) {
    if (row + 1 >= block.offsets.size()) return {};
    const std::size_t begin = block.offsets[row], end = block.offsets[row + 1];
    if (column.type == ColumnType::Other) return "(" + column.typeName + ")";
    if (column.isScalar()) return begin < end ? formatElement(column, block, begin, precision) : std::string{};
    // A string column with one string per cell reads as a scalar.
    if (column.type == ColumnType::String && end - begin == 1 && !column.variableLength)
        return formatElement(column, block, begin, precision);

    std::string out = "[";
    const std::size_t n = end - begin;
    const std::size_t shown = maxElements == 0 ? n : std::min(n, maxElements);
    for (std::size_t i = 0; i < shown; ++i) {
        if (i) out += ", ";
        std::string text = formatElement(column, block, begin + i, precision);
        if (column.type == ColumnType::String) text = "'" + text + "'";
        out += text;
    }
    if (shown < n) out += ", …";
    return out + "]";
}

std::vector<double> columnAsDoubles(TableReader& table, std::size_t column) {
    const auto& cols = table.columns();
    if (column >= cols.size()) throw std::invalid_argument("no column " + std::to_string(column));
    const TableColumn& c = cols[column];
    if (!c.isNumeric() || !c.isScalar())
        throw std::invalid_argument("column " + c.name + " is not a numeric scalar column");
    std::vector<double> out;
    out.reserve(static_cast<std::size_t>(table.rowCount()));
    constexpr std::uint64_t kBlock = 1 << 20;
    for (std::uint64_t first = 0; first < table.rowCount(); first += kBlock) {
        const ColumnBlock block = table.read(column, first, kBlock);
        for (std::size_t r = 0; r < block.rowCount(); ++r)
            out.push_back(block.offsets[r] < block.offsets[r + 1] ? block.number(block.offsets[r])
                                                                   : std::numeric_limits<double>::quiet_NaN());
    }
    return out;
}

const char* columnTypeName(ColumnType type) {
    switch (type) {
    case ColumnType::Bool: return "bool";
    case ColumnType::Int: return "int";
    case ColumnType::UInt: return "uint";
    case ColumnType::Float: return "float";
    case ColumnType::Complex: return "complex";
    case ColumnType::String: return "string";
    case ColumnType::Other: return "other";
    }
    return "other";
}

} // namespace fv
