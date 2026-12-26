#include "fv/core/Series.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace fv {

const std::vector<double>& SeriesValues::vector() const {
    static const std::vector<double> none;
    return values_ ? *values_ : none;
}

dip::Image SeriesValues::image() const {
    if (empty()) return {};
    // DIPlib has no read-only images; the segment keeps the vector alive.
    auto* data = const_cast<double*>(values_->data());
    const dip::DataSegment segment(std::const_pointer_cast<std::vector<double>>(values_), data);
    return dip::Image(segment, data, dip::DT_DFLOAT, dip::UnsignedArray{size()}, dip::IntegerArray{1});
}

std::string Quantity::label() const { return unit.empty() ? name : name + " [" + unit + "]"; }

double Series::at(std::size_t i) const {
    if (const auto* steps = std::get_if<Steps>(&position)) return steps->start + static_cast<double>(i) * steps->step;
    if (const auto* points = std::get_if<Points>(&position)) return points->at[i];
    const SeriesValues& edges = std::get<Bins>(position).edges;
    return 0.5 * (edges[i] + edges[i + 1]);
}

std::optional<double> Series::equalStep() const {
    if (const auto* steps = std::get_if<Steps>(&position)) return steps->step;
    const auto* bins = std::get_if<Bins>(&position);
    const std::vector<double>& p = bins ? bins->edges.vector() : std::get<Points>(position).at.vector();
    if (p.size() < 2) return std::nullopt;
    const double step = (p.back() - p.front()) / static_cast<double>(p.size() - 1);
    if (!(step > 0.0) || !std::isfinite(step)) return std::nullopt;
    // Rounding: of the step's own digits, and of large positions such as dates.
    const double rounding =
        1e-6 * step + 4.0 * std::numeric_limits<double>::epsilon() * std::max(std::abs(p.front()), std::abs(p.back()));
    if (rounding > 0.5 * step) return std::nullopt;   // cannot be told
    for (std::size_t i = 0; i < p.size(); ++i)
        if (!(std::abs(p[i] - (p.front() + static_cast<double>(i) * step)) <= rounding)) return std::nullopt;
    return step;
}

void Series::check() const {
    const auto fail = [this](const std::string& what) { throw std::invalid_argument(title + ": " + what); };
    if (const auto* steps = std::get_if<Steps>(&position)) {
        if (!std::isfinite(steps->start) || !(steps->step > 0.0) || !std::isfinite(steps->step))
            fail("the step between points must be more than 0");
    } else if (const auto* points = std::get_if<Points>(&position)) {
        if (points->at.size() != size()) fail("there must be one position for each value");
    } else {
        const std::vector<double>& edges = std::get<Bins>(position).edges.vector();
        if (edges.size() != size() + 1 && !(edges.empty() && values.empty()))
            fail("bins need one more edge than values");
        for (std::size_t i = 1; i < edges.size(); ++i)
            if (!(edges[i] > edges[i - 1])) fail("bin edges must increase");
    }
    if (!error.empty() && error.size() != size()) fail("there must be one error for each value");
    if (!xError.empty() && xError.size() != size()) fail("there must be one position error for each value");
    if (!excluded.empty() && excluded.size() != size()) fail("there must be one exclusion mark for each value");
    for (const Detail& d : details)
        if (std::visit([](const auto& v) { return v.size(); }, d.values) != size())
            fail("\"" + d.what.name + "\" must have one entry for each value");
}

EqualSamples equalSamples(const Series& series) {
    if (series.size() < 2) throw std::invalid_argument(series.title + " has too few samples");
    const std::optional<double> step = series.equalStep();
    if (!step)
        throw std::invalid_argument(series.title + " is not equally spaced in " +
                                    (series.x.name.empty() ? std::string("x") : series.x.name));
    EqualSamples out{series.values.vector(), *step};
    for (std::size_t i = 0; i < series.excluded.size(); ++i)
        if (series.excluded[i]) out.values[i] = std::numeric_limits<double>::quiet_NaN();
    return out;
}

} // namespace fv
