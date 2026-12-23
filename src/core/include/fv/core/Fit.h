#pragma once
// Fitting models to histograms (docs/DESIGN.md §7, "Histogram fitting"):
// a registry of models (Gaussian, Poisson, gamma, ...), each a density in
// counts per data unit, fitted to a histogram's bins with Ceres Solver by
// Poisson likelihood or weighted least squares. No GUI.

#include "fv/core/export.h"

#include <cstddef>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fv {

/// What a model parameter measures, for showing it with the right unit.
enum class FitUnit {
    Counts,     ///< a number of pixels (areas)
    Data,       ///< the data's unit (positions, widths, gains per photon)
    PerData,    ///< counts per data unit (backgrounds)
    PerData2,   ///< counts per data unit² (background slopes)
    None,       ///< a pure number (shapes, means of counts)
};

struct FitParameterInfo {
    std::string name;          ///< e.g. "sigma"
    std::string label;         ///< e.g. "σ"
    FitUnit unit = FitUnit::None;
    std::string description;   ///< for tooltips
    std::optional<double> lower;   ///< the model's own bound (e.g. σ > 0), used unless one is given
    std::optional<double> upper;
};

struct FitModelInfo {
    std::string id;            ///< e.g. "gauss"
    std::string name;          ///< e.g. "Gaussian"
    std::string description;
    std::vector<FitParameterInfo> parameters;
};

/// Every model, in menu order.
FV_CORE_EXPORT const std::vector<FitModelInfo>& fitModels();
/// The model with this id; nullptr if none.
FV_CORE_EXPORT const FitModelInfo* findFitModel(const std::string& id);

/// How the fit judges a model against the bins.
enum class FitStatistic {
    Poisson,        ///< Poisson likelihood (Cash): right for any counts; the default
    LeastSquares,   ///< χ² with σ = √max(n, 1): the usual one for large counts
};
FV_CORE_EXPORT const char* fitStatisticName(FitStatistic statistic);   ///< "poisson", "least_squares"
FV_CORE_EXPORT std::optional<FitStatistic> fitStatisticFromName(const std::string& name);

/// What the user says about one parameter. Unset fields mean: guessed from
/// the data, free, the model's own bounds.
struct FitParameterSpec {
    std::optional<double> value;   ///< start value (the result, when fixed)
    bool fixed = false;
    std::optional<double> lower;
    std::optional<double> upper;
    friend bool operator==(const FitParameterSpec&, const FitParameterSpec&) = default;
};

struct FitOptions {
    std::string model = "gauss";
    double low = 0.0;      ///< the fit range: bins whose centres lie in [low, high]
    double high = 0.0;
    FitStatistic statistic = FitStatistic::Poisson;
    bool integrate = false;   ///< integrate the model over each bin (Simpson) rather than at its centre
    std::map<std::string, FitParameterSpec> parameters;   ///< by parameter name
    int maxIterations = 200;
};

struct FV_CORE_EXPORT FitResult {
    std::string model;
    std::vector<std::string> names;    ///< the model's parameters, in order
    std::vector<double> start;         ///< the values the fit started from
    std::vector<double> values;
    std::vector<double> errors;        ///< 1σ; 0 for fixed parameters, NaN if not known
    std::vector<double> covariance;    ///< names.size()² values, row-major; empty if not known
    std::vector<bool> fixed;
    FitStatistic statistic = FitStatistic::Poisson;
    double statisticValue = 0.0;       ///< Poisson deviance or χ²
    int ndf = 0;                       ///< bins in range − free parameters
    std::size_t bins = 0;              ///< bins in range
    double low = 0.0, high = 0.0;      ///< the range used
    int iterations = 0;
    bool converged = false;
    std::string message;               ///< why it did not converge, else empty
    std::vector<std::pair<std::string, double>> derived;   ///< e.g. {"FWHM", 9.7}, {"peak", 1234}

    /// The value of a parameter by name; NaN if there is none.
    double value(const std::string& name) const;
    double error(const std::string& name) const;
};

/// Start values guessed from the bins in [low, high] (moments, peak),
/// one per parameter of the model. Throws std::invalid_argument for an
/// unknown model or a range with no counts.
FV_CORE_EXPORT std::vector<double> guessFit(const std::string& model, const std::vector<double>& edges,
                                            const std::vector<double>& counts, double low, double high);

/// Fits the model to the bins (edges: bins + 1, increasing; counts: per
/// bin, not cumulative) whose centres lie in [options.low, options.high].
/// Throws std::invalid_argument for an unknown model or parameter, bad
/// bounds, or fewer bins than free parameters. A fit that does not
/// converge still returns, with converged false and a message.
FV_CORE_EXPORT FitResult fitHistogram(const std::vector<double>& edges, const std::vector<double>& counts,
                                      const FitOptions& options);

/// The model's density at x, in counts per data unit: times a bin's width
/// it is the expected count of a bin at x. For drawing the curve.
FV_CORE_EXPORT double fitDensity(const std::string& model, const std::vector<double>& values, double x);

} // namespace fv
