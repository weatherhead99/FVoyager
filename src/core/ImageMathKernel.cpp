// ExprTk, for Image Math's element-wise kernels. Only what the translated
// expressions use is compiled in: no strings, I/O, vector operations,
// loops' break/continue or return.
#define exprtk_disable_string_capabilities
#define exprtk_disable_rtl_io
#define exprtk_disable_rtl_io_file
#define exprtk_disable_rtl_vecops
#define exprtk_disable_return_statement
#define exprtk_disable_break_continue
#define exprtk_disable_superscalar_unroll

#include "ImageMathKernel.h"

#include <exprtk.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <limits>
#include <stdexcept>

namespace fv::math::detail {

namespace {

// Functions ExprTk lacks.
struct IsNan final : exprtk::ifunction<double> {
    IsNan() : exprtk::ifunction<double>(1) {}
    double operator()(const double& x) override { return std::isnan(x) ? 1.0 : 0.0; }
};
struct IsInf final : exprtk::ifunction<double> {
    IsInf() : exprtk::ifunction<double>(1) {}
    double operator()(const double& x) override { return std::isinf(x) ? 1.0 : 0.0; }
};
struct IsFinite final : exprtk::ifunction<double> {
    IsFinite() : exprtk::ifunction<double>(1) {}
    double operator()(const double& x) override { return std::isfinite(x) ? 1.0 : 0.0; }
};


// Bitwise operations. Values are doubles here, whatever the pixel type, so
// these take whole numbers up to 2^53, which a double holds exactly, as
// signed ones of any width. Anything else gives NaN: numpy refuses it, and
// rounding would hide the mistake.
constexpr double kNoBits = std::numeric_limits<double>::quiet_NaN();
bool whole(double x) {
    return std::isfinite(x) && x == std::trunc(x);
}
bool hasBits(double x) {
    return whole(x) && std::abs(x) <= 9007199254740992.0;
}
double shiftLeft(double x, double n) {
    if (!whole(x) || !whole(n) || n < 0) return kNoBits;
    return std::ldexp(x, static_cast<int>(std::min(n, 2100.0)));   // more: 0 or infinite anyway
}
double shiftRight(double x, double n) {
    if (!whole(x) || !whole(n) || n < 0) return kNoBits;
    return std::floor(std::ldexp(x, -static_cast<int>(std::min(n, 1074.0))));   // so that -1 stays below 0
}
template <typename Op>
double bits(double x, double y, Op op) {
    if (!hasBits(x) || !hasBits(y)) return kNoBits;
    return static_cast<double>(op(static_cast<std::int64_t>(x), static_cast<std::int64_t>(y)));
}
double bitAnd(double x, double y) {
    return bits(x, y, [](std::int64_t a, std::int64_t b) { return a & b; });
}
double bitOr(double x, double y) {
    return bits(x, y, [](std::int64_t a, std::int64_t b) { return a | b; });
}
double bitXor(double x, double y) {
    return bits(x, y, [](std::int64_t a, std::int64_t b) { return a ^ b; });
}
double bitNot(double x) {
    return hasBits(x) ? -x - 1.0 : kNoBits;
}

} // namespace

struct Kernel::Impl {
    std::deque<double> values;   // stable addresses
    IsNan isNan;
    IsInf isInf;
    IsFinite isFinite;
    exprtk::symbol_table<double> symbols;
    exprtk::expression<double> expression;
};

Kernel::Kernel(const std::string& text, std::size_t variables) : impl_(std::make_unique<Impl>()) {
    Impl& d = *impl_;
    d.values.resize(variables, 0.0);
    for (std::size_t i = 0; i < variables; ++i) d.symbols.add_variable("v" + std::to_string(i), d.values[i]);
    d.symbols.add_constant("nan", std::numeric_limits<double>::quiet_NaN());
    d.symbols.add_function("isnan", d.isNan);
    d.symbols.add_function("isinf", d.isInf);
    d.symbols.add_function("isfinite", d.isFinite);
    d.symbols.add_function("fv_shl", shiftLeft);
    d.symbols.add_function("fv_shr", shiftRight);
    d.symbols.add_function("fv_and", bitAnd);
    d.symbols.add_function("fv_or", bitOr);
    d.symbols.add_function("fv_xor", bitXor);
    d.symbols.add_function("fv_not", bitNot);
    d.symbols.add_constants();   // pi, epsilon, inf
    d.expression.register_symbol_table(d.symbols);
    exprtk::parser<double> parser;
    if (!parser.compile(text, d.expression)) throw std::runtime_error(parser.error());
}

Kernel::~Kernel() = default;

double& Kernel::variable(std::size_t i) {
    return impl_->values[i];
}

double Kernel::value() {
    return impl_->expression.value();
}

} // namespace fv::math::detail
