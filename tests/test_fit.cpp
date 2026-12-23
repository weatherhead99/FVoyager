// Fitting models to histograms (fv/core/Fit.h): synthetic histograms with
// known answers, exact and with Poisson noise from a portable generator.
#include "testing.h"

#include "fv/core/Fit.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

using namespace fv;

namespace {

struct Histogram {
    std::vector<double> edges, counts;
};

std::vector<double> edgesFrom(double low, double high, double width) {
    std::vector<double> e;
    const int n = static_cast<int>(std::lround((high - low) / width));
    for (int i = 0; i <= n; ++i) e.push_back(low + width * i);
    return e;
}

/// Counts as the integral of `density` over each bin (Simpson, many steps).
Histogram integrated(const std::vector<double>& edges, const std::function<double(double)>& density) {
    Histogram h{edges, {}};
    for (std::size_t i = 0; i + 1 < edges.size(); ++i) {
        const double a = edges[i], b = edges[i + 1];
        constexpr int steps = 64;
        const double step = (b - a) / steps;
        double sum = density(a) + density(b);
        for (int k = 1; k < steps; ++k) sum += density(a + k * step) * (k % 2 ? 4.0 : 2.0);
        h.counts.push_back(sum * step / 3.0);
    }
    return h;
}

double normalCdf(double x, double mu, double sigma) { return 0.5 * std::erfc(-(x - mu) / (sigma * std::numbers::sqrt2)); }

Histogram gaussian(const std::vector<double>& edges, double area, double mu, double sigma, double background = 0.0) {
    Histogram h{edges, {}};
    for (std::size_t i = 0; i + 1 < edges.size(); ++i)
        h.counts.push_back(area * (normalCdf(edges[i + 1], mu, sigma) - normalCdf(edges[i], mu, sigma)) +
                           background * (edges[i + 1] - edges[i]));
    return h;
}

/// splitmix64: the same numbers everywhere (std:: distributions are not).
struct Random {
    std::uint64_t state;
    double uniform() {
        std::uint64_t z = (state += 0x9E3779B97F4A7C15ull);
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        z ^= z >> 31;
        return (static_cast<double>(z >> 11) + 0.5) / 9007199254740992.0;
    }
    /// A Poisson draw by inversion (fine for the means here).
    double poisson(double mean) {
        if (mean <= 0.0) return 0.0;
        if (mean > 500.0) {   // normal approximation, Box-Muller
            const double r = std::sqrt(-2.0 * std::log(uniform())) * std::cos(2.0 * std::numbers::pi * uniform());
            return std::max(0.0, std::round(mean + std::sqrt(mean) * r));
        }
        const double u = uniform();
        double p = std::exp(-mean), cdf = p;
        int k = 0;
        while (u > cdf && k < 100000) {
            ++k;
            p *= mean / k;
            cdf += p;
        }
        return k;
    }
};

Histogram noisy(Histogram h, std::uint64_t seed) {
    Random rng{seed};
    for (double& c : h.counts) c = rng.poisson(c);
    return h;
}

FitOptions options(const std::string& model, double low = 0.0, double high = 0.0) {
    FitOptions o;
    o.model = model;
    o.low = low;
    o.high = high;
    return o;
}

bool throwsInvalid(const std::function<void()>& f, const std::string& part) {
    try {
        f();
    } catch (const std::invalid_argument& e) {
        return std::string(e.what()).find(part) != std::string::npos;
    }
    return false;
}

} // namespace

int main() {
    fv::test::run("models", [] {
        FV_CHECK(fitModels().size() >= 9);
        const FitModelInfo* g = findFitModel("gauss");
        FV_CHECK(g && g->parameters.size() == 3 && g->parameters[2].name == "sigma");
        FV_CHECK(!findFitModel("nope"));
        for (const FitModelInfo& m : fitModels()) FV_CHECK(!m.id.empty() && !m.parameters.empty());
        FV_CHECK(fitStatisticFromName("poisson") == FitStatistic::Poisson);
        FV_CHECK(fitStatisticFromName(fitStatisticName(FitStatistic::LeastSquares)) == FitStatistic::LeastSquares);
        FV_CHECK(!fitStatisticFromName("other"));
        FV_CHECK_NEAR(fitDensity("gauss", {1000, 10, 2}, 10), 1000 / (2 * std::sqrt(2 * std::numbers::pi)), 1e-9);
    });

    fv::test::run("gaussian, exact", [] {
        const Histogram h = gaussian(edgesFrom(70, 130, 1), 1e5, 100, 5);
        FitOptions o = options("gauss");
        o.integrate = true;
        const FitResult r = fitHistogram(h.edges, h.counts, o);
        FV_CHECK(r.converged);
        FV_CHECK_NEAR(r.value("mu"), 100, 1e-4);
        FV_CHECK_NEAR(r.value("sigma"), 5, 1e-3);
        FV_CHECK_NEAR(r.value("area"), 1e5, 50);
        FV_CHECK(r.bins == 60 && r.ndf == 57 && r.covariance.size() == 9);
        FV_CHECK(r.statisticValue < 1e-3);
        FV_CHECK(r.derived.size() == 1 && r.derived[0].first == "FWHM");
        FV_CHECK_NEAR(r.derived[0].second, 2.354820045 * r.value("sigma"), 1e-9);

        // At bin centres the binning widens it: σ² + w²/12.
        const FitResult c = fitHistogram(h.edges, h.counts, options("gauss"));
        FV_CHECK_NEAR(c.value("sigma"), std::sqrt(25.0 + 1.0 / 12.0), 3e-3);
    });

    fv::test::run("gaussian with noise", [] {
        const Histogram h = noisy(gaussian(edgesFrom(70, 130, 1), 1e5, 100, 5), 1);
        for (FitStatistic s : {FitStatistic::Poisson, FitStatistic::LeastSquares}) {
            FitOptions o = options("gauss");
            o.statistic = s;
            o.integrate = true;
            const FitResult r = fitHistogram(h.edges, h.counts, o);
            FV_CHECK(r.converged);
            const double muErr = r.error("mu"), sigmaErr = r.error("sigma");
            // σ/√N = 0.0158 for the centre; σ/√(2N) = 0.0112 for σ.
            FV_CHECK(muErr > 0.012 && muErr < 0.02);
            FV_CHECK(sigmaErr > 0.008 && sigmaErr < 0.015);
            FV_CHECK(std::abs(r.value("mu") - 100) < 4 * muErr);
            FV_CHECK(std::abs(r.value("sigma") - 5) < 4 * sigmaErr);
            FV_CHECK(r.statisticValue / r.ndf > 0.4 && r.statisticValue / r.ndf < 2.0);
        }
    });

    fv::test::run("range, fixed and bounds", [] {
        const Histogram h = gaussian(edgesFrom(70, 130, 1), 1e5, 100, 5);
        const FitResult ranged = fitHistogram(h.edges, h.counts, options("gauss", 90, 110));
        FV_CHECK(ranged.bins == 20 && ranged.low == 90 && ranged.high == 110);

        FitOptions fixed = options("gauss");
        fixed.parameters["sigma"] = FitParameterSpec{5.5, true, std::nullopt, std::nullopt};
        const FitResult f = fitHistogram(h.edges, h.counts, fixed);
        FV_CHECK(f.value("sigma") == 5.5 && f.error("sigma") == 0.0 && f.fixed[2] && !f.fixed[1]);
        FV_CHECK(f.ndf == 58 && f.error("mu") > 0.0);
        FV_CHECK_NEAR(f.value("mu"), 100, 1e-3);

        FitOptions bounded = options("gauss");
        bounded.parameters["mu"] = FitParameterSpec{std::nullopt, false, std::nullopt, 99.0};
        const FitResult b = fitHistogram(h.edges, h.counts, bounded);
        FV_CHECK(b.value("mu") <= 99.0 && b.value("mu") > 98.99);

        // A start value given is where the fit starts.
        FitOptions started = options("gauss");
        started.parameters["mu"] = FitParameterSpec{97.0, false, std::nullopt, std::nullopt};
        const FitResult s = fitHistogram(h.edges, h.counts, started);
        FV_CHECK(s.start[1] == 97.0);
        FV_CHECK_NEAR(s.value("mu"), 100, 1e-3);

        // Everything fixed: no fit, only the statistic.
        FitOptions all = options("gauss");
        for (const char* p : {"area", "mu", "sigma"}) all.parameters[p] = FitParameterSpec{1.0, true, std::nullopt, std::nullopt};
        const FitResult a = fitHistogram(h.edges, h.counts, all);
        FV_CHECK(a.converged && a.values == (std::vector<double>{1.0, 1.0, 1.0}) && a.statisticValue > 0.0);
    });

    fv::test::run("gaussian on a background", [] {
        const Histogram h = gaussian(edgesFrom(60, 140, 1), 2e4, 100, 4, 50.0);
        FitOptions o = options("gauss_const");
        o.integrate = true;
        const FitResult r = fitHistogram(h.edges, h.counts, o);
        FV_CHECK(r.converged);
        FV_CHECK_NEAR(r.value("background"), 50, 0.05);
        FV_CHECK_NEAR(r.value("sigma"), 4, 1e-3);

        Histogram sloped = h;
        for (std::size_t i = 0; i < sloped.counts.size(); ++i) sloped.counts[i] += 0.5 * (0.5 * (h.edges[i] + h.edges[i + 1]) - 100);
        FitOptions l = options("gauss_linear");
        l.integrate = true;
        const FitResult s = fitHistogram(sloped.edges, sloped.counts, l);
        FV_CHECK(s.converged);
        FV_CHECK_NEAR(s.value("slope"), 0.5, 0.01);
        FV_CHECK_NEAR(s.value("mu"), 100, 1e-3);
    });

    fv::test::run("two gaussians", [] {
        const Histogram a = gaussian(edgesFrom(30, 110, 1), 3e4, 50, 3);
        const Histogram b = gaussian(a.edges, 2e4, 80, 4);
        Histogram h = a;
        for (std::size_t i = 0; i < h.counts.size(); ++i) h.counts[i] += b.counts[i];
        FitOptions o = options("gauss2");
        o.integrate = true;
        o.parameters["mu1"] = FitParameterSpec{48.0, false, std::nullopt, std::nullopt};
        o.parameters["mu2"] = FitParameterSpec{82.0, false, std::nullopt, std::nullopt};
        const FitResult r = fitHistogram(h.edges, h.counts, o);
        FV_CHECK(r.converged);
        FV_CHECK_NEAR(r.value("mu1"), 50, 1e-3);
        FV_CHECK_NEAR(r.value("sigma2"), 4, 1e-3);
        FV_CHECK_NEAR(r.value("area2"), 2e4, 20);
    });

    fv::test::run("poisson", [] {
        // Whole-number data: bins one wide, centred on the counts.
        const std::vector<double> edges = edgesFrom(-0.5, 20.5, 1);
        Histogram h{edges, {}};
        for (int k = 0; k <= 20; ++k) h.counts.push_back(5e4 * std::exp(k * std::log(3.2) - 3.2 - std::lgamma(k + 1.0)));
        const FitResult r = fitHistogram(h.edges, h.counts, options("poisson"));
        FV_CHECK(r.converged);
        FV_CHECK_NEAR(r.value("lambda"), 3.2, 1e-6);
        FV_CHECK_NEAR(r.value("area"), 5e4, 1.0);
    });

    fv::test::run("poisson and gaussian (photon counting)", [] {
        // offset 100, 20 ADU per photon, read noise 3, 1.5 photons on average.
        const double area = 2e5, lambda = 1.5, gain = 20, offset = 100, noise = 3;
        Histogram h{edgesFrom(80, 260, 1), {}};
        for (std::size_t i = 0; i + 1 < h.edges.size(); ++i) {
            double c = 0.0;
            for (int k = 0; k < 40; ++k)
                c += std::exp(k * std::log(lambda) - lambda - std::lgamma(k + 1.0)) *
                     (normalCdf(h.edges[i + 1], offset + gain * k, noise) - normalCdf(h.edges[i], offset + gain * k, noise));
            h.counts.push_back(area * c);
        }
        FitOptions o = options("poisson_gauss");
        o.integrate = true;
        o.parameters["gain"] = FitParameterSpec{18.0, false, 1.0, std::nullopt};
        o.parameters["offset"] = FitParameterSpec{101.0, false, std::nullopt, std::nullopt};
        o.parameters["lambda"] = FitParameterSpec{1.2, false, std::nullopt, std::nullopt};
        const FitResult r = fitHistogram(h.edges, h.counts, o);
        FV_CHECK(r.converged);
        FV_CHECK_NEAR(r.value("gain"), gain, 0.01);
        FV_CHECK_NEAR(r.value("offset"), offset, 0.01);
        FV_CHECK_NEAR(r.value("noise"), noise, 0.01);
        FV_CHECK_NEAR(r.value("lambda"), lambda, 1e-3);
    });

    fv::test::run("gamma, log-normal, lorentzian", [] {
        const auto check = [](const std::string& model, std::vector<double> truth, std::vector<double> edges,
                              std::map<std::string, FitParameterSpec> specs, double tolerance) {
            const Histogram h = integrated(edges, [&](double x) { return fitDensity(model, truth, x); });
            FitOptions o = options(model);
            o.integrate = true;
            o.parameters = std::move(specs);
            const FitResult r = fitHistogram(h.edges, h.counts, o);
            FV_CHECK(r.converged);
            for (std::size_t i = 0; i < truth.size(); ++i)
                if (std::abs(r.values[i] - truth[i]) > tolerance * std::max(1.0, std::abs(truth[i])))
                    fv::test::fail(__FILE__, __LINE__,
                                   model + " " + r.names[i] + ": " + std::to_string(r.values[i]) + " vs " +
                                       std::to_string(truth[i]));
        };
        check("gamma", {1e5, 3.0, 20.0, 0.0}, edgesFrom(0, 400, 2),
              {{"offset", FitParameterSpec{0.0, true, std::nullopt, std::nullopt}}}, 1e-3);
        check("lognormal", {1e5, 4.0, 0.3}, edgesFrom(10, 200, 1), {}, 1e-3);
        check("lorentz", {1e5, 50.0, 3.0}, edgesFrom(0, 100, 0.5), {}, 1e-3);
    });

    fv::test::run("errors", [] {
        const Histogram h = gaussian(edgesFrom(70, 130, 1), 1e5, 100, 5);
        FV_CHECK(throwsInvalid([&] { fitHistogram(h.edges, h.counts, options("nope")); }, "no model"));
        FitOptions unknown = options("gauss");
        unknown.parameters["tau"] = FitParameterSpec{};
        FV_CHECK(throwsInvalid([&] { fitHistogram(h.edges, h.counts, unknown); }, "no parameter"));
        FitOptions noValue = options("gauss");
        noValue.parameters["mu"] = FitParameterSpec{std::nullopt, true, std::nullopt, std::nullopt};
        FV_CHECK(throwsInvalid([&] { fitHistogram(h.edges, h.counts, noValue); }, "needs a value"));
        FitOptions empty = options("gauss");
        empty.parameters["mu"] = FitParameterSpec{std::nullopt, false, 5.0, 4.0};
        FV_CHECK(throwsInvalid([&] { fitHistogram(h.edges, h.counts, empty); }, "bounds"));
        FV_CHECK(throwsInvalid([&] { fitHistogram(h.edges, h.counts, options("gauss", 100, 101)); }, "at least 3 bins"));
        FV_CHECK(throwsInvalid([&] { fitHistogram({0, 1}, {1, 2}, options("gauss")); }, "one more edge"));
        FV_CHECK(throwsInvalid([&] { fitHistogram(h.edges, std::vector<double>(h.counts.size(), 0.0), options("gauss")); },
                               "no counts"));
        FV_CHECK(guessFit("gauss2", h.edges, h.counts, 0, 0).size() == 6);
    });

    return fv::test::report();
}
