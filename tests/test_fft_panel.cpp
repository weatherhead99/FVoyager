// The FFT panel's plots of a data series' spectrum.

#include "testing.h"
#include "panel_fixture.h"
#include "Fft.h"

#include "fv/core/Series.h"

#include <qwt_scale_div.h>
#include <qwt_text.h>

#include <cmath>
#include <numbers>

using namespace fv;
using namespace fv::plugins::fft;
using fv::test::settle;

namespace {

constexpr int kSamples = 64;

struct Fixture : fv::test::PanelFixture<Plugin, Panel> {
    Fixture() : PanelFixture("fft", fv::test::makeImage(32, 32, [](int x, int y) { return x + y; })) {
        host->addSeries("test", "Test", "Tests", [] {   // 8 periods, on a level
            Series s;
            s.title = "Test";
            s.x = {"time", "s"};
            s.position = Series::Steps{0.0, 0.5};
            std::vector<double> y;
            for (int i = 0; i < kSamples; ++i) y.push_back(3.0 + std::cos(2.0 * std::numbers::pi * 8.0 * i / kSamples));
            s.values = std::move(y);
            return s;
        });
        dock->show();
        settle();
    }
    /// The upper plot (0) or the lower one.
    ui::SeriesPlot* plot(int i) const {
        auto plots = panel->findChildren<ui::SeriesPlot*>();
        std::sort(plots.begin(), plots.end(), [](auto* a, auto* b) { return a->y() < b->y(); });
        return plots.at(i);
    }
    const Series& series(int i) const { return plot(i)->curves().at(0).series; }
};

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    const fv::test::IsolatedSettings settings;

    fv::test::run("magnitude and phase", [] {
        Fixture f;
        f.call({{"source", "test"}, {"form", "polar"}});
        settle(300);
        const Series& s = f.series(0);
        FV_CHECK(s.size() == kSamples / 2 && s.at(0) == 0.0);   // the frequencies from 0 up
        FV_CHECK_NEAR(s.at(8), 0.25, 1e-12);                    // 8 periods in 32 s
        FV_CHECK_NEAR(s.values[8], kSamples / 2.0, 1e-6);
        FV_CHECK(f.plot(0)->logY() && !f.plot(1)->logY());
        // Round-off elsewhere does not stretch the axis: it is drawn at its foot.
        FV_CHECK(f.plot(0)->axisScaleDiv(QwtAxis::YLeft).lowerBound() > 1e-3);
        FV_CHECK(f.plot(0)->axisTitle(QwtAxis::XBottom).text() == "frequency [cycles / s]");
        FV_CHECK(f.plot(0)->axisTitle(QwtAxis::YLeft).text() == "Magnitude" &&
                 f.plot(1)->axisTitle(QwtAxis::YLeft).text() == "Phase [rad]");
        FV_CHECK_NEAR(f.series(1).values[8], 0.0, 1e-6);
    });

    fv::test::run("autocorrelation, and no spectrum", [] {
        Fixture f;
        f.call({{"source", "test"}, {"form", "polar"}});
        f.host->callRemote("fft", "autocorrelation", "{}");
        settle(300);
        FV_CHECK(!f.plot(0)->logY() && f.plot(0)->axisTitle(QwtAxis::XBottom).text() == "lag [s]");
        FV_CHECK_NEAR(f.series(0).values[0], 1.0, 1e-9);
        f.host->addSeries("uneven", "Uneven", "Tests", [] {
            Series u;
            u.position = Series::Points{std::vector<double>{0, 1, 5}};
            u.values = std::vector<double>{1, 2, 3};
            return u;
        });
        f.host->callRemote("fft", "psd", "{\"source\": \"uneven\"}");
        settle(300);
        FV_CHECK(f.plot(0)->curves().empty() && f.plot(1)->curves().empty());
    });

    return fv::test::report();
}
