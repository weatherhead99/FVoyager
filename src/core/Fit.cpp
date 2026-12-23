#include "fv/core/Fit.h"

#include <ceres/ceres.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <stdexcept>

namespace fv {

namespace {

constexpr double kTiny = std::numeric_limits<double>::min();
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kFwhmPerSigma = 2.354820045030949;   // 2√(2 ln 2)

// --- Jet helpers --------------------------------------------------------------

inline double scalar(double v) { return v; }
template <typename T, int N>
double scalar(const ceres::Jet<T, N>& j) {
    return j.a;
}

/// ψ(x) for x > 0: recurrence up to 6, then the asymptotic series.
double digamma(double x) {
    double r = 0.0;
    while (x < 6.0) {
        r -= 1.0 / x;
        x += 1.0;
    }
    const double f = 1.0 / (x * x);
    return r + std::log(x) - 0.5 / x -
           f * (1.0 / 12 - f * (1.0 / 120 - f * (1.0 / 252 - f * (1.0 / 240 - f / 132))));
}

inline double lgammaT(double x) { return std::lgamma(x); }
template <int N>
ceres::Jet<double, N> lgammaT(const ceres::Jet<double, N>& x) {
    return ceres::Jet<double, N>(std::lgamma(x.a), digamma(x.a) * x.v);
}

// --- Models -------------------------------------------------------------------

enum Model { Gauss, GaussConst, GaussLinear, Gauss2, Poisson, PoissonGauss, Gamma, LogNormal, Lorentz };

std::vector<FitModelInfo> makeModels() {
    const auto area = [](const std::string& name, const std::string& label) {
        return FitParameterInfo{name, label, FitUnit::Counts, "Pixels in the peak (the area under it)", 0.0, std::nullopt};
    };
    const auto mu = [](const std::string& name, const std::string& label) {
        return FitParameterInfo{name, label, FitUnit::Data, "Centre of the peak", std::nullopt, std::nullopt};
    };
    const auto sigma = [](const std::string& name, const std::string& label) {
        return FitParameterInfo{name, label, FitUnit::Data, "Standard deviation (e.g. the read noise of a bias)", kTiny,
                                std::nullopt};
    };
    const FitParameterInfo background{"background", "b", FitUnit::PerData,
                                      "Background under the peak, in counts per data unit", std::nullopt, std::nullopt};
    const FitParameterInfo slope{"slope", "s", FitUnit::PerData2, "Change of the background per data unit, about μ",
                                 std::nullopt, std::nullopt};
    const FitParameterInfo lambda{"lambda", "λ", FitUnit::None, "Mean number of counts (photons, electrons)", 1e-9,
                                  std::nullopt};
    return {
        {"gauss", "Gaussian", "A normal distribution: noise, a bias frame's read noise", {area("area", "N"), mu("mu", "μ"), sigma("sigma", "σ")}},
        {"gauss_const", "Gaussian + constant", "A Gaussian on a flat background",
         {area("area", "N"), mu("mu", "μ"), sigma("sigma", "σ"), background}},
        {"gauss_linear", "Gaussian + line", "A Gaussian on a sloping background",
         {area("area", "N"), mu("mu", "μ"), sigma("sigma", "σ"), background, slope}},
        {"gauss2", "Two Gaussians", "Two normal distributions, e.g. two populations of pixels",
         {area("area1", "N₁"), mu("mu1", "μ₁"), sigma("sigma1", "σ₁"), area("area2", "N₂"), mu("mu2", "μ₂"),
          sigma("sigma2", "σ₂")}},
        {"poisson", "Poisson", "Counts (whole numbers) with mean λ, e.g. photons or electrons per pixel",
         {area("area", "N"), lambda}},
        {"poisson_gauss", "Poisson ⊗ Gaussian", "Photon counting: λ photons on average, each adding the gain, "
                                                "blurred by the read noise; data = offset + gain·k + noise",
         {area("area", "N"), lambda,
          FitParameterInfo{"gain", "g", FitUnit::Data, "Data units per count (e.g. ADU per photon)", std::nullopt,
                           std::nullopt},
          FitParameterInfo{"offset", "x₀", FitUnit::Data, "Data value of zero counts (the bias level)", std::nullopt,
                           std::nullopt},
          FitParameterInfo{"noise", "σ", FitUnit::Data, "Read noise, in data units", kTiny, std::nullopt}}},
        {"gamma", "Gamma", "A skewed distribution of positive values above an offset",
         {area("area", "N"),
          FitParameterInfo{"shape", "k", FitUnit::None, "Shape: 1 is exponential, large is nearly Gaussian", 1e-6,
                           std::nullopt},
          FitParameterInfo{"scale", "θ", FitUnit::Data, "Scale", kTiny, std::nullopt},
          FitParameterInfo{"offset", "x₀", FitUnit::Data, "Where the distribution starts", std::nullopt,
                           std::nullopt}}},
        {"lognormal", "Log-normal", "Positive values whose logarithm is normally distributed",
         {area("area", "N"),
          FitParameterInfo{"mu", "μ", FitUnit::None, "Mean of ln(x)", std::nullopt, std::nullopt},
          FitParameterInfo{"sigma", "σ", FitUnit::None, "Standard deviation of ln(x)", kTiny, std::nullopt}}},
        {"lorentz", "Lorentzian", "A Cauchy (Lorentz) peak: heavier tails than a Gaussian",
         {area("area", "N"), mu("x0", "x₀"),
          FitParameterInfo{"gamma", "γ", FitUnit::Data, "Half width at half maximum", kTiny, std::nullopt}}},
    };
}

int modelIndex(const std::string& id) {
    const auto& models = fitModels();
    for (std::size_t i = 0; i < models.size(); ++i)
        if (models[i].id == id) return static_cast<int>(i);
    return -1;
}

template <typename T>
T gaussPdf(const T& area, const T& mu, const T& sigma, double x) {
    using std::exp;
    const T z = (x - mu) / sigma;
    return area / (sigma * std::sqrt(2.0 * std::numbers::pi)) * exp(-0.5 * z * z);
}

/// Counts per data unit at x.
template <typename T>
T density(int model, const T* p, double x) {
    using std::exp;
    using std::log;
    switch (model) {
    case Gauss:
        return gaussPdf(p[0], p[1], p[2], x);
    case GaussConst:
        return gaussPdf(p[0], p[1], p[2], x) + p[3];
    case GaussLinear:
        return gaussPdf(p[0], p[1], p[2], x) + p[3] + p[4] * (x - p[1]);
    case Gauss2:
        return gaussPdf(p[0], p[1], p[2], x) + gaussPdf(p[3], p[4], p[5], x);
    case Poisson: {
        if (x < 0.0) return T(0.0);
        return p[0] * exp(x * log(p[1]) - p[1] - std::lgamma(x + 1.0));
    }
    case PoissonGauss: {
        const double lambda = std::max(scalar(p[1]), 1e-9);
        const int kMax = static_cast<int>(std::min(10000.0, std::ceil(lambda + 10.0 * std::sqrt(lambda) + 10.0)));
        T sum(0.0);
        for (int k = 0; k <= kMax; ++k) {
            const T pk = exp(static_cast<double>(k) * log(p[1]) - p[1] - std::lgamma(k + 1.0));
            sum += pk * gaussPdf(T(1.0), p[3] + p[2] * static_cast<double>(k), p[4], x);
        }
        return p[0] * sum;
    }
    case Gamma: {
        const T t = x - p[3];
        if (scalar(t) <= 0.0) return T(0.0);
        return p[0] * exp((p[1] - 1.0) * log(t) - t / p[2] - lgammaT(p[1]) - p[1] * log(p[2]));
    }
    case LogNormal: {
        if (x <= 0.0) return T(0.0);
        const T z = (std::log(x) - p[1]) / p[2];
        return p[0] / (x * p[2] * std::sqrt(2.0 * std::numbers::pi)) * exp(-0.5 * z * z);
    }
    case Lorentz: {
        const T d = x - p[1];
        return p[0] / std::numbers::pi * p[2] / (d * d + p[2] * p[2]);
    }
    default:
        return T(0.0);
    }
}

// --- Bins and residuals -------------------------------------------------------

struct Bins {
    std::vector<double> lo, hi, n;
    double low = 0.0, high = 0.0;
};

Bins binsInRange(const std::vector<double>& edges, const std::vector<double>& counts, double low, double high) {
    if (edges.size() != counts.size() + 1 || counts.empty())
        throw std::invalid_argument("fit: the histogram needs one more edge than bins");
    const bool all = !(high > low);
    Bins b;
    for (std::size_t i = 0; i < counts.size(); ++i) {
        const double centre = 0.5 * (edges[i] + edges[i + 1]);
        if (!all && (centre < low || centre > high)) continue;
        if (!(edges[i + 1] > edges[i]) || !std::isfinite(counts[i])) continue;
        b.lo.push_back(edges[i]);
        b.hi.push_back(edges[i + 1]);
        b.n.push_back(std::max(0.0, counts[i]));
    }
    b.low = all ? edges.front() : low;
    b.high = all ? edges.back() : high;
    return b;
}

template <typename T>
T expected(int model, const T* p, double a, double b, bool integrate) {
    const double w = b - a;
    if (!integrate) return density(model, p, 0.5 * (a + b)) * w;
    return (density(model, p, a) + 4.0 * density(model, p, 0.5 * (a + b)) + density(model, p, b)) * (w / 6.0);
}

/// Poisson deviance residual: its square summed over bins is the Cash
/// statistic's difference from a perfect model, 2 Σ (m − n + n ln(n/m)).
template <typename T>
T poissonResidual(T m, double n) {
    using std::log;
    using std::sqrt;
    if (scalar(m) < 1e-300) m = T(1e-300);
    if (n <= 0.0) return sqrt(2.0 * m);
    const T diff = m - n;
    const T dev = 2.0 * (diff + n * log(n / m));
    // Near m = n, √dev has no derivative: use its linear form there.
    if (scalar(dev) < 1e-18) return diff / std::sqrt(n);
    return scalar(diff) >= 0.0 ? sqrt(dev) : -sqrt(dev);
}

struct Residuals {
    int model = 0;
    const Bins* bins = nullptr;
    bool integrate = false;
    FitStatistic statistic = FitStatistic::Poisson;

    template <typename T>
    bool operator()(T const* const* params, T* residuals) const {
        const T* p = params[0];
        for (std::size_t i = 0; i < bins->n.size(); ++i) {
            const T m = expected(model, p, bins->lo[i], bins->hi[i], integrate);
            const double n = bins->n[i];
            residuals[i] = statistic == FitStatistic::Poisson ? poissonResidual(m, n)
                                                              : (m - n) / std::sqrt(std::max(n, 1.0));
        }
        return true;
    }
};

// --- Guesses ------------------------------------------------------------------

struct Moments {
    double total = 0.0, mean = 0.0, sd = 0.0;
    double peakX = 0.0, peakDensity = 0.0;   ///< the fullest bin's centre and counts per data unit
    double width = 1.0;                      ///< typical bin width
    double edgeDensity = 0.0;                ///< counts per data unit at the range's ends
};

Moments moments(const Bins& b, double background) {
    Moments m;
    double sum = 0.0, sumX = 0.0, sumXX = 0.0;
    for (std::size_t i = 0; i < b.n.size(); ++i) {
        const double w = b.hi[i] - b.lo[i], c = 0.5 * (b.lo[i] + b.hi[i]);
        const double n = std::max(0.0, b.n[i] - background * w);
        sum += n;
        sumX += n * c;
        if (b.n[i] / w > m.peakDensity) {
            m.peakDensity = b.n[i] / w;
            m.peakX = c;
        }
    }
    m.width = (b.hi.back() - b.lo.front()) / static_cast<double>(b.n.size());
    m.total = sum;
    m.mean = sum > 0.0 ? sumX / sum : 0.5 * (b.lo.front() + b.hi.back());
    for (std::size_t i = 0; i < b.n.size(); ++i) {
        const double w = b.hi[i] - b.lo[i], c = 0.5 * (b.lo[i] + b.hi[i]);
        sumXX += std::max(0.0, b.n[i] - background * w) * (c - m.mean) * (c - m.mean);
    }
    m.sd = std::max(sum > 0.0 ? std::sqrt(sumXX / sum) : 0.0, 0.5 * m.width);
    const std::size_t last = b.n.size() - 1;
    m.edgeDensity = 0.5 * (b.n.front() / (b.hi.front() - b.lo.front()) + b.n[last] / (b.hi[last] - b.lo[last]));
    return m;
}

std::vector<double> guess(int model, const Bins& b) {
    const Moments m = moments(b, 0.0);
    if (!(m.total > 0.0)) throw std::invalid_argument("fit: no counts in the fit range");
    switch (model) {
    case Gauss:
        return {m.total, m.mean, m.sd};
    case GaussConst:
    case GaussLinear: {
        const double bg = std::min(m.edgeDensity, 0.5 * m.peakDensity);
        Moments s = moments(b, bg);
        if (!(s.total > 0.0)) s = m;
        std::vector<double> v{s.total, s.mean, s.sd, bg};
        if (model == GaussLinear) v.push_back(0.0);
        return v;
    }
    case Gauss2:
        return {0.5 * m.total, m.mean - 0.5 * m.sd, 0.5 * m.sd, 0.5 * m.total, m.mean + 0.5 * m.sd, 0.5 * m.sd};
    case Poisson:
        return {m.total, std::max(m.mean, 1e-3)};
    case PoissonGauss: {
        // Rough: the fullest bin is taken for zero counts, one count on average.
        const double gain = std::max(m.mean - m.peakX, m.sd);
        return {m.total, 1.0, gain, m.peakX, std::max(0.3 * m.sd, 0.5 * m.width)};
    }
    case Gamma: {
        const double offset = std::min(0.0, b.lo.front());
        const double shifted = std::max(m.mean - offset, m.width);
        const double var = m.sd * m.sd;
        return {m.total, std::max(shifted * shifted / var, 1e-3), std::max(var / shifted, kTiny), offset};
    }
    case LogNormal: {
        double sum = 0.0, sumL = 0.0, sumLL = 0.0;
        for (std::size_t i = 0; i < b.n.size(); ++i) {
            const double c = 0.5 * (b.lo[i] + b.hi[i]);
            if (c <= 0.0) continue;
            sum += b.n[i];
            sumL += b.n[i] * std::log(c);
        }
        if (!(sum > 0.0)) throw std::invalid_argument("fit: a log-normal needs counts above 0");
        const double meanL = sumL / sum;
        for (std::size_t i = 0; i < b.n.size(); ++i) {
            const double c = 0.5 * (b.lo[i] + b.hi[i]);
            if (c > 0.0) sumLL += b.n[i] * (std::log(c) - meanL) * (std::log(c) - meanL);
        }
        return {sum, meanL, std::max(std::sqrt(sumLL / sum), 1e-3)};
    }
    case Lorentz: {
        // Half width at half maximum, from the bins either side of the peak.
        double left = m.peakX, right = m.peakX;
        for (std::size_t i = 0; i < b.n.size(); ++i) {
            const double c = 0.5 * (b.lo[i] + b.hi[i]);
            if (b.n[i] / (b.hi[i] - b.lo[i]) >= 0.5 * m.peakDensity) {
                left = std::min(left, c);
                right = std::max(right, c);
            }
        }
        return {m.total, m.peakX, std::max(0.5 * (right - left), 0.5 * m.width)};
    }
    default:
        return {};
    }
}

std::vector<std::pair<std::string, double>> derived(int model, const std::vector<double>& v) {
    switch (model) {
    case Gauss:
    case GaussConst:
    case GaussLinear:
        return {{"FWHM", kFwhmPerSigma * v[2]}};
    case Gauss2:
        return {{"FWHM₁", kFwhmPerSigma * v[2]}, {"FWHM₂", kFwhmPerSigma * v[5]}};
    case PoissonGauss:
        return {{"mean", v[3] + v[2] * v[1]}};
    case Gamma: {
        std::vector<std::pair<std::string, double>> d{{"mean", v[3] + v[1] * v[2]}};
        if (v[1] >= 1.0) d.emplace_back("mode", v[3] + (v[1] - 1.0) * v[2]);
        return d;
    }
    case LogNormal:
        return {{"mean", std::exp(v[1] + 0.5 * v[2] * v[2])}, {"mode", std::exp(v[1] - v[2] * v[2])}};
    case Lorentz:
        return {{"FWHM", 2.0 * v[2]}};
    default:
        return {};
    }
}

int checkedModel(const std::string& id) {
    const int model = modelIndex(id);
    if (model < 0) throw std::invalid_argument("fit: no model named \"" + id + "\"");
    return model;
}

} // namespace

const std::vector<FitModelInfo>& fitModels() {
    static const std::vector<FitModelInfo> models = makeModels();
    return models;
}

const FitModelInfo* findFitModel(const std::string& id) {
    const int i = modelIndex(id);
    return i < 0 ? nullptr : &fitModels()[static_cast<std::size_t>(i)];
}

const char* fitStatisticName(FitStatistic statistic) {
    return statistic == FitStatistic::Poisson ? "poisson" : "least_squares";
}

std::optional<FitStatistic> fitStatisticFromName(const std::string& name) {
    if (name == "poisson") return FitStatistic::Poisson;
    if (name == "least_squares" || name == "chi2") return FitStatistic::LeastSquares;
    return std::nullopt;
}

double FitResult::value(const std::string& name) const {
    for (std::size_t i = 0; i < names.size(); ++i)
        if (names[i] == name) return values[i];
    return kNaN;
}

double FitResult::error(const std::string& name) const {
    for (std::size_t i = 0; i < names.size(); ++i)
        if (names[i] == name) return errors[i];
    return kNaN;
}

std::vector<double> guessFit(const std::string& model, const std::vector<double>& edges,
                             const std::vector<double>& counts, double low, double high) {
    const int m = checkedModel(model);
    const Bins b = binsInRange(edges, counts, low, high);
    if (b.n.empty()) throw std::invalid_argument("fit: no bins in the fit range");
    return guess(m, b);
}

double fitDensity(const std::string& model, const std::vector<double>& values, double x) {
    const int m = checkedModel(model);
    if (values.size() != fitModels()[static_cast<std::size_t>(m)].parameters.size())
        throw std::invalid_argument("fit: wrong number of values for \"" + model + "\"");
    return density(m, values.data(), x);
}

FitResult fitHistogram(const std::vector<double>& edges, const std::vector<double>& counts, const FitOptions& options) {
    const int model = checkedModel(options.model);
    const FitModelInfo& info = fitModels()[static_cast<std::size_t>(model)];
    for (const auto& [name, spec] : options.parameters) {
        const auto it = std::find_if(info.parameters.begin(), info.parameters.end(),
                                     [&](const FitParameterInfo& p) { return p.name == name; });
        if (it == info.parameters.end())
            throw std::invalid_argument("fit: " + info.name + " has no parameter \"" + name + "\"");
        if (spec.lower && spec.upper && !(*spec.lower < *spec.upper))
            throw std::invalid_argument("fit: the bounds of \"" + name + "\" are empty");
        if (spec.fixed && !spec.value) throw std::invalid_argument("fit: fixed \"" + name + "\" needs a value");
    }
    const Bins bins = binsInRange(edges, counts, options.low, options.high);
    if (bins.n.empty()) throw std::invalid_argument("fit: no bins in the fit range");

    const std::size_t np = info.parameters.size();
    FitResult result;
    result.model = info.id;
    result.statistic = options.statistic;
    result.bins = bins.n.size();
    result.low = bins.low;
    result.high = bins.high;
    for (const FitParameterInfo& p : info.parameters) result.names.push_back(p.name);

    // Start values: given ones, else guessed (only when something is not given).
    std::vector<double> start(np, kNaN);
    std::vector<int> fixedIndices;
    result.fixed.assign(np, false);
    std::vector<std::optional<double>> lower(np), upper(np);
    bool needGuess = false;
    for (std::size_t i = 0; i < np; ++i) {
        const FitParameterInfo& p = info.parameters[i];
        const auto it = options.parameters.find(p.name);
        const FitParameterSpec spec = it == options.parameters.end() ? FitParameterSpec{} : it->second;
        if (spec.value) start[i] = *spec.value;
        else needGuess = true;
        result.fixed[i] = spec.fixed;
        if (spec.fixed) fixedIndices.push_back(static_cast<int>(i));
        lower[i] = spec.lower ? spec.lower : p.lower;
        upper[i] = spec.upper ? spec.upper : p.upper;
        if (lower[i] && upper[i] && !(*lower[i] < *upper[i]))
            throw std::invalid_argument("fit: the bounds of \"" + p.name + "\" are empty");
    }
    if (needGuess) {
        const std::vector<double> g = guess(model, bins);
        for (std::size_t i = 0; i < np; ++i)
            if (std::isnan(start[i])) start[i] = g[i];
    }
    // A free start value must lie inside its bounds.
    for (std::size_t i = 0; i < np; ++i) {
        if (result.fixed[i]) continue;
        if (lower[i] && start[i] <= *lower[i]) start[i] = upper[i] ? 0.5 * (*lower[i] + *upper[i]) : *lower[i] + std::max(1e-6, std::abs(*lower[i]) * 1e-3);
        if (upper[i] && start[i] >= *upper[i]) start[i] = lower[i] ? 0.5 * (*lower[i] + *upper[i]) : *upper[i] - std::max(1e-6, std::abs(*upper[i]) * 1e-3);
    }
    result.start = start;

    const int freeCount = static_cast<int>(np) - static_cast<int>(fixedIndices.size());
    if (static_cast<int>(bins.n.size()) < freeCount)
        throw std::invalid_argument("fit: " + info.name + " needs at least " + std::to_string(freeCount) +
                                    " bins in the fit range");
    result.ndf = static_cast<int>(bins.n.size()) - freeCount;

    std::vector<double> values = start;
    ceres::Problem problem;
    auto* functor = new Residuals{model, &bins, options.integrate, options.statistic};
    auto* costFunction = new ceres::DynamicAutoDiffCostFunction<Residuals, 4>(functor);
    costFunction->AddParameterBlock(static_cast<int>(np));
    costFunction->SetNumResiduals(static_cast<int>(bins.n.size()));
    problem.AddResidualBlock(costFunction, nullptr, values.data());
    if (freeCount == 0) {
        problem.SetParameterBlockConstant(values.data());
    } else {
        if (!fixedIndices.empty())
            problem.SetManifold(values.data(), new ceres::SubsetManifold(static_cast<int>(np), fixedIndices));
        for (std::size_t i = 0; i < np; ++i) {
            if (result.fixed[i]) continue;
            if (lower[i]) problem.SetParameterLowerBound(values.data(), static_cast<int>(i), *lower[i]);
            if (upper[i]) problem.SetParameterUpperBound(values.data(), static_cast<int>(i), *upper[i]);
        }
    }

    if (freeCount > 0) {
        ceres::Solver::Options solverOptions;
        solverOptions.linear_solver_type = ceres::DENSE_QR;
        solverOptions.max_num_iterations = std::max(1, options.maxIterations);
        solverOptions.logging_type = ceres::SILENT;
        solverOptions.minimizer_progress_to_stdout = false;
        ceres::Solver::Summary summary;
        ceres::Solve(solverOptions, &problem, &summary);
        result.iterations = summary.num_successful_steps + summary.num_unsuccessful_steps;
        result.converged = summary.termination_type == ceres::CONVERGENCE;
        if (!result.converged)
            result.message = summary.termination_type == ceres::NO_CONVERGENCE
                                 ? "stopped after " + std::to_string(result.iterations) + " iterations"
                                 : summary.message;
    } else {
        result.converged = true;
    }
    result.values = values;

    // The statistic at the result.
    {
        double cost = 0.0;
        problem.Evaluate(ceres::Problem::EvaluateOptions(), &cost, nullptr, nullptr, nullptr);
        result.statisticValue = 2.0 * cost;
    }

    // Errors from the covariance (in the free parameters' directions).
    result.errors.assign(np, kNaN);
    for (int i : fixedIndices) result.errors[static_cast<std::size_t>(i)] = 0.0;
    if (freeCount > 0) {
        ceres::Covariance::Options covOptions;
        covOptions.algorithm_type = ceres::DENSE_SVD;
        covOptions.null_space_rank = -1;   // tolerate (and drop) directions the data do not fix
        ceres::Covariance covariance(covOptions);
        const std::vector<std::pair<const double*, const double*>> blocks{{values.data(), values.data()}};
        std::vector<double> cov(np * np, 0.0);
        if (covariance.Compute(blocks, &problem) && covariance.GetCovarianceBlock(values.data(), values.data(), cov.data())) {
            double scale = 1.0;
            if (options.statistic == FitStatistic::LeastSquares && result.ndf > 0)
                scale = result.statisticValue / result.ndf;
            for (double& c : cov) c *= scale;
            for (std::size_t i = 0; i < np; ++i)
                if (!result.fixed[i]) result.errors[i] = std::sqrt(std::max(0.0, cov[i * np + i]));
            result.covariance = std::move(cov);
        }
    }
    result.derived = derived(model, result.values);
    return result;
}

} // namespace fv
