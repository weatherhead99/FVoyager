#include "fv/core/Overscan.h"

#include "PlaneAccess.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <type_traits>

namespace fv {

namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();

/// Median (mean of the middle two for an even count) or mean; NaN if empty.
/// Reorders `v`.
double statistic(std::vector<double>& v, OverscanStatistic s) {
    if (v.empty()) return kNaN;
    if (s == OverscanStatistic::Mean) return std::accumulate(v.begin(), v.end(), 0.0) / double(v.size());
    const std::size_t mid = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(mid), v.end());
    const double upper = v[mid];
    if (v.size() % 2 == 1) return upper;
    const double lower = *std::max_element(v.begin(), v.begin() + std::ptrdiff_t(mid));
    return 0.5 * (lower + upper);
}

double medianOf(std::vector<double> v) { return statistic(v, OverscanStatistic::Median); }

/// Valid samples of `plane` in `rect` (inside the image), row by row.
template <typename Visit>
void forEachValid(const PlaneView& plane, const PixelRect& rect, Visit&& visit) {
    detail::visitPlane(plane, [&](const auto* data) {
        for (long long y = rect.y0; y <= rect.y1; ++y) {
            const auto* row = data + std::ptrdiff_t(y) * plane.strideY;
            for (long long x = rect.x0; x <= rect.x1; ++x) {
                const auto v = row[std::ptrdiff_t(x) * plane.strideX];
                if (detail::isValidSample(v, plane.blank)) visit(x, y, static_cast<double>(v));
            }
        }
    });
}

/// Fills the NaN entries of `v`: linearly between finite neighbours, with
/// the nearest finite value beyond the ends. Unchanged if all are NaN.
void fillGaps(std::vector<double>& v) {
    std::ptrdiff_t last = -1;   // index of the previous finite value
    const auto n = std::ptrdiff_t(v.size());
    for (std::ptrdiff_t i = 0; i < n; ++i) {
        if (!std::isfinite(v[std::size_t(i)])) continue;
        if (last < 0) {
            std::fill(v.begin(), v.begin() + i, v[std::size_t(i)]);
        } else if (i - last > 1) {
            const double a = v[std::size_t(last)], b = v[std::size_t(i)];
            for (std::ptrdiff_t k = last + 1; k < i; ++k) v[std::size_t(k)] = a + (b - a) * double(k - last) / double(i - last);
        }
        last = i;
    }
    if (last >= 0) std::fill(v.begin() + last + 1, v.end(), v[std::size_t(last)]);
}

} // namespace

const char* overscanMethodName(OverscanMethod m) {
    switch (m) {
    case OverscanMethod::Constant: return "constant";
    case OverscanMethod::PerLine: return "line";
    case OverscanMethod::Polynomial: return "polynomial";
    }
    return "line";
}

std::optional<OverscanMethod> overscanMethodFromName(const std::string& name) {
    for (OverscanMethod m : {OverscanMethod::Constant, OverscanMethod::PerLine, OverscanMethod::Polynomial})
        if (name == overscanMethodName(m)) return m;
    if (name == "row" || name == "column") return OverscanMethod::PerLine;
    return std::nullopt;
}

const char* overscanStatisticName(OverscanStatistic s) { return s == OverscanStatistic::Mean ? "mean" : "median"; }

std::optional<OverscanStatistic> overscanStatisticFromName(const std::string& name) {
    if (name == "median") return OverscanStatistic::Median;
    if (name == "mean") return OverscanStatistic::Mean;
    return std::nullopt;
}

const char* overscanAxisName(OverscanAxis a) {
    switch (a) {
    case OverscanAxis::Auto: return "auto";
    case OverscanAxis::Rows: return "rows";
    case OverscanAxis::Columns: return "columns";
    }
    return "auto";
}

std::optional<OverscanAxis> overscanAxisFromName(const std::string& name) {
    for (OverscanAxis a : {OverscanAxis::Auto, OverscanAxis::Rows, OverscanAxis::Columns})
        if (name == overscanAxisName(a)) return a;
    return std::nullopt;
}

double OverscanModel::at(std::size_t x, std::size_t y) const {
    const std::size_t i = perRow ? y : x;
    return i < model.size() ? model[i] : kNaN;
}

double chebyshevValue(const std::vector<double>& c, double t) {
    // Clenshaw recurrence.
    double b1 = 0.0, b2 = 0.0;
    for (std::size_t k = c.size(); k-- > 1;) {
        const double b0 = 2.0 * t * b1 - b2 + c[k];
        b2 = b1;
        b1 = b0;
    }
    return c.empty() ? 0.0 : t * b1 - b2 + c[0];
}

std::vector<double> chebyshevFit(const std::vector<double>& t, const std::vector<double>& y, int order) {
    const std::size_t n = std::min(t.size(), y.size());
    if (n == 0) return {};
    const std::size_t m = std::min<std::size_t>(std::size_t(std::max(order, 0)) + 1, n);
    // A (n x m, column-major) with A[i][k] = T_k(t_i); least squares by Householder QR.
    std::vector<double> a(n * m), b(y.begin(), y.begin() + std::ptrdiff_t(n));
    for (std::size_t i = 0; i < n; ++i) {
        double tPrev = 1.0, tCur = t[i];
        a[i] = 1.0;
        if (m > 1) a[n + i] = tCur;
        for (std::size_t k = 2; k < m; ++k) {
            const double next = 2.0 * t[i] * tCur - tPrev;
            a[k * n + i] = next;
            tPrev = tCur;
            tCur = next;
        }
    }
    std::vector<double> diag(m, 0.0);
    for (std::size_t k = 0; k < m; ++k) {
        double* col = &a[k * n];
        double norm = 0.0;
        for (std::size_t i = k; i < n; ++i) norm += col[i] * col[i];
        norm = std::sqrt(norm);
        if (norm == 0.0) continue;   // degenerate column: its coefficient stays 0
        const double alpha = col[k] > 0 ? -norm : norm;
        col[k] -= alpha;             // v = x - alpha e_k, stored in place
        double vNorm2 = 0.0;
        for (std::size_t i = k; i < n; ++i) vNorm2 += col[i] * col[i];
        const auto reflect = [&](double* target) {
            double dot = 0.0;
            for (std::size_t i = k; i < n; ++i) dot += col[i] * target[i];
            const double f = 2.0 * dot / vNorm2;
            for (std::size_t i = k; i < n; ++i) target[i] -= f * col[i];
        };
        for (std::size_t j = k + 1; j < m; ++j) reflect(&a[j * n]);
        reflect(b.data());
        diag[k] = alpha;   // R[k][k]
    }
    // Back substitution: R c = Q^T b (R above the diagonal is in a[j * n + k], j > k).
    std::vector<double> c(m, 0.0);
    for (std::size_t k = m; k-- > 0;) {
        if (diag[k] == 0.0) continue;
        double s = b[k];
        for (std::size_t j = k + 1; j < m; ++j) s -= a[j * n + k] * c[j];
        c[k] = s / diag[k];
    }
    return c;
}

OverscanModel fitOverscan(const PlaneView& plane, PixelRect overscan, const std::optional<PixelRect>& data,
                          const OverscanOptions& options) {
    if (!plane.valid()) throw std::invalid_argument("no image");
    const PixelRect image{0, static_cast<long long>(plane.width) - 1, 0, static_cast<long long>(plane.height) - 1};
    OverscanModel m;
    m.region = overscan.intersected(image);
    if (m.region.empty()) throw std::invalid_argument("the overscan region is outside the image");
    m.perRow = options.axis == OverscanAxis::Rows ||
               (options.axis == OverscanAxis::Auto && m.region.height() >= m.region.width());

    // Skip the pixels next to the data: columns for a per-row model, rows otherwise.
    m.used = m.region;
    if (options.skip > 0) {
        const PixelRect towards = data && !data->empty() ? *data : image;
        if (m.perRow) {
            const bool dataBefore = double(towards.x0 + towards.x1) < double(m.region.x0 + m.region.x1);
            if (dataBefore) m.used.x0 += options.skip;
            else m.used.x1 -= options.skip;
        } else {
            const bool dataBefore = double(towards.y0 + towards.y1) < double(m.region.y0 + m.region.y1);
            if (dataBefore) m.used.y0 += options.skip;
            else m.used.y1 -= options.skip;
        }
        if (m.used.empty())
            throw std::invalid_argument("skipping " + std::to_string(options.skip) + " " +
                                        (m.perRow ? "columns" : "rows") + " leaves no overscan pixels");
    }

    const std::size_t imageLines = m.perRow ? plane.height : plane.width;
    // One statistic per line.
    const long long first = m.perRow ? m.used.y0 : m.used.x0;
    const long long last = m.perRow ? m.used.y1 : m.used.x1;
    std::vector<std::vector<double>> perLine(std::size_t(last - first + 1));
    std::vector<double> all;   // Constant: every pixel
    const bool constant = options.method == OverscanMethod::Constant;
    forEachValid(plane, m.used, [&](long long x, long long y, double v) {
        perLine[std::size_t((m.perRow ? y : x) - first)].push_back(v);
        if (constant) all.push_back(v);
        ++m.pixelsUsed;
    });
    if (m.pixelsUsed == 0) throw std::invalid_argument("the overscan region has no valid pixels");
    m.lines.resize(perLine.size());
    m.measured.resize(perLine.size());
    m.rejected.assign(perLine.size(), false);
    for (std::size_t i = 0; i < perLine.size(); ++i) {
        m.lines[i] = double(first + std::ptrdiff_t(i));
        m.measured[i] = statistic(perLine[i], options.statistic);
    }

    if (constant) {
        m.model.assign(imageLines, statistic(all, options.statistic));
    } else if (options.method == OverscanMethod::PerLine) {
        // Covered lines: their value (gaps interpolated); the rest: the nearest end.
        m.model.assign(imageLines, kNaN);
        for (std::size_t i = 0; i < perLine.size(); ++i) m.model[std::size_t(first) + i] = m.measured[i];
        fillGaps(m.model);
    } else {
        m.domainMin = double(first);
        m.domainMax = double(last);
        const double half = 0.5 * (m.domainMax - m.domainMin);
        const auto toT = [&](double line) { return half > 0 ? (line - m.domainMin) / half - 1.0 : 0.0; };
        for (std::size_t i = 0; i < m.measured.size(); ++i) m.rejected[i] = !std::isfinite(m.measured[i]);
        for (int iteration = 0;; ++iteration) {
            std::vector<double> t, y;
            for (std::size_t i = 0; i < m.measured.size(); ++i)
                if (!m.rejected[i]) {
                    t.push_back(toT(m.lines[i]));
                    y.push_back(m.measured[i]);
                }
            m.coefficients = chebyshevFit(t, y, options.order);
            if (options.clipSigma <= 0 || iteration >= options.clipIterations) break;
            // Robust sigma of the residuals of the lines kept (1.4826 MAD).
            std::vector<double> residuals;
            for (std::size_t i = 0; i < m.measured.size(); ++i)
                if (!m.rejected[i]) residuals.push_back(m.measured[i] - chebyshevValue(m.coefficients, toT(m.lines[i])));
            const double center = medianOf(residuals);
            for (double& r : residuals) r = std::abs(r - center);
            // Floor: float round-off alone must not reject noiseless lines.
            double scale = 0.0;
            for (std::size_t i = 0; i < m.measured.size(); ++i)
                if (!m.rejected[i]) scale = std::max(scale, std::abs(m.measured[i]));
            const double sigma = std::max(1.4826 * medianOf(residuals), 1e-6 * scale);
            if (!(sigma > 0)) break;
            bool changed = false;
            for (std::size_t i = 0; i < m.measured.size(); ++i) {
                if (!std::isfinite(m.measured[i])) continue;
                const double r = m.measured[i] - chebyshevValue(m.coefficients, toT(m.lines[i]));
                const bool reject = std::abs(r - center) > options.clipSigma * sigma;
                changed = changed || reject != m.rejected[i];
                m.rejected[i] = reject;
            }
            if (!changed) break;
        }
        m.model.resize(imageLines);
        for (std::size_t i = 0; i < imageLines; ++i) m.model[i] = chebyshevValue(m.coefficients, toT(double(i)));
    }

    double sum = 0.0, sum2 = 0.0;
    std::size_t kept = 0;
    for (std::size_t i = 0; i < m.measured.size(); ++i) {
        const double model = m.model[std::size_t(first) + i];
        sum += model;
        if (!std::isfinite(m.measured[i]) || m.rejected[i]) continue;
        const double r = m.measured[i] - model;
        sum2 += r * r;
        ++kept;
    }
    m.level = sum / double(m.measured.size());
    m.rms = kept ? std::sqrt(sum2 / double(kept)) : 0.0;
    return m;
}

dip::Image subtractOverscan(const PlaneView& plane, const OverscanModel& model) {
    if (!plane.valid()) throw std::invalid_argument("no image");
    using DT = dip::DataType::DT;
    const DT dt = plane.type.dt;
    const bool single = dt == DT::BIN || dt == DT::UINT8 || dt == DT::SINT8 || dt == DT::UINT16 ||
                        dt == DT::SINT16 || dt == DT::SFLOAT;
    dip::Image out({plane.width, plane.height}, 1, single ? dip::DT_SFLOAT : dip::DT_DFLOAT);
    const auto fill = [&](auto* o) {
        using Out = std::remove_pointer_t<decltype(o)>;
        detail::visitPlane(plane, [&](const auto* data) {
            for (std::size_t y = 0; y < plane.height; ++y) {
                const auto* row = data + std::ptrdiff_t(y) * plane.strideY;
                Out* dst = o + y * plane.width;
                for (std::size_t x = 0; x < plane.width; ++x) {
                    const auto v = row[std::ptrdiff_t(x) * plane.strideX];
                    dst[x] = detail::isValidSample(v, plane.blank)
                                 ? static_cast<Out>(static_cast<double>(v) - model.at(x, y))
                                 : std::numeric_limits<Out>::quiet_NaN();
                }
            }
        });
    };
    if (single) fill(static_cast<float*>(out.Origin()));
    else fill(static_cast<double*>(out.Origin()));
    return out;
}

} // namespace fv
