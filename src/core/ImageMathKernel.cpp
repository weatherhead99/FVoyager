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

#include <cmath>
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
