// 1-D data series: positions, equal spacing, checks, and use as an image.

#include "testing.h"

#include "fv/core/Series.h"

#include <diplib/statistics.h>

#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

using namespace fv;

namespace {

Series points(std::vector<double> at) {
    Series s;
    s.title = "curve";
    s.x = {"mean signal", "ADU"};
    s.values = std::vector<double>(at.size(), 1.0);
    s.position = Series::Points{std::move(at)};
    return s;
}

} // namespace

int main() {
    fv::test::run("positions", [] {
        Series s;
        s.values = {{4.0, 5.0, 6.0}};
        s.position = Series::Steps{10.0, 2.5};
        s.check();
        FV_CHECK(s.size() == 3 && s.at(0) == 10.0 && s.at(2) == 15.0 && s.equalStep() == 2.5);
        s.position = Series::Bins{{{0.0, 1.0, 3.0, 7.0}}};
        s.check();
        FV_CHECK(s.at(0) == 0.5 && s.at(2) == 5.0 && !s.equalStep());
        s.position = Series::Bins{{{0.0, 2.0, 4.0, 6.0}}};
        FV_CHECK(s.equalStep() == 2.0);
        s.position = Series::Points{{{3.0, 1.0, 2.0}}};
        s.check();
        FV_CHECK(s.at(1) == 1.0 && !s.equalStep());
        FV_CHECK((Quantity{"distance", "px"}.label() == "distance [px]") && (Quantity{"row", ""}.label() == "row"));
    });

    fv::test::run("equal spacing", [] {
        std::vector<double> tenths, seconds, nudged;
        for (int i = 0; i < 1000; ++i) {
            tenths.push_back(0.1 * i);                       // inexact in binary
            seconds.push_back(2461400.5 + i / 86400.0);      // dates: few digits left for the step
            nudged.push_back(i == 500 ? 500.01 : i);
        }
        FV_CHECK_NEAR(points(tenths).equalStep().value_or(0), 0.1, 1e-12);
        FV_CHECK_NEAR(points(seconds).equalStep().value_or(0) * 86400.0, 1.0, 1e-6);
        FV_CHECK(!points(nudged).equalStep());
        FV_CHECK(!points({5.0, 4.0, 3.0}).equalStep());      // decreasing
        FV_CHECK(!points({1.0, 1.0, 1.0}).equalStep());
        FV_CHECK(!points({0.0, std::numeric_limits<double>::quiet_NaN(), 2.0}).equalStep());
        FV_CHECK(!points({1.0}).equalStep() && !points({}).equalStep());
    });

    fv::test::run("samples for a transform", [] {
        Series s = points({0.0, 0.5, 1.0});
        s.values = {{1.0, 2.0, 3.0}};
        s.excluded = {false, true, false};
        const EqualSamples e = equalSamples(s);
        FV_CHECK(e.spacing == 0.5 && e.values[0] == 1.0 && std::isnan(e.values[1]) && e.values[2] == 3.0);
        FV_CHECK(s.values[1] == 2.0);   // the series keeps it
        FV_CHECK_THROWS(equalSamples(points({1.0})), std::invalid_argument);
        try {
            equalSamples(points({100.0, 1000.0, 30000.0}));
            FV_CHECK(false);
        } catch (const std::invalid_argument& err) {
            FV_CHECK(std::string(err.what()) == "curve is not equally spaced in mean signal");
        }
    });

    fv::test::run("a photon transfer curve", [] {
        Series s = points({5000.0, 100.0, 60000.0});
        s.values = {{2500.0, 75.0, 11000.0}};
        s.error = {{20.0, 1.0, 300.0}};
        s.xError = {{3.0, 0.5, 9.0}};
        s.excluded = {false, false, true};
        s.details = {{{"exposures", ""}, std::vector<std::string>{"3+4", "1+2", "5+6"}},
                     {{"exposure time", "s"}, std::vector<double>{5.0, 0.1, 60.0}}};
        s.check();
        Series wrong = s;
        wrong.error = {{1.0}};
        FV_CHECK_THROWS(wrong.check(), std::invalid_argument);
        wrong = s;
        wrong.xError = {{1.0}};
        FV_CHECK_THROWS(wrong.check(), std::invalid_argument);
        wrong = s;
        wrong.excluded = {true};
        FV_CHECK_THROWS(wrong.check(), std::invalid_argument);
        wrong = s;
        wrong.details[0].values = std::vector<std::string>{"1+2"};
        FV_CHECK_THROWS(wrong.check(), std::invalid_argument);
        wrong = s;
        wrong.position = Series::Points{{{1.0}}};
        FV_CHECK_THROWS(wrong.check(), std::invalid_argument);
        wrong.position = Series::Steps{0.0, 0.0};
        FV_CHECK_THROWS(wrong.check(), std::invalid_argument);
        wrong.position = Series::Bins{{{0.0, 1.0, 2.0}}};
        FV_CHECK_THROWS(wrong.check(), std::invalid_argument);
        wrong.position = Series::Bins{{{0.0, 1.0, 1.0, 2.0}}};
        FV_CHECK_THROWS(wrong.check(), std::invalid_argument);
        Series().check();   // empty is fine
    });

    fv::test::run("values as an image", [] {
        dip::Image img;
        {
            const SeriesValues v(std::vector<double>{1.0, 2.0, 6.0});
            const SeriesValues copy = v;
            img = copy.image();
            FV_CHECK(img.Origin() == static_cast<const void*>(v.vector().data()));   // not copied
        }
        // The image keeps the numbers when the series is gone.
        FV_CHECK(img.Dimensionality() == 1 && img.Size(0) == 3 && img.DataType() == dip::DT_DFLOAT);
        FV_CHECK(dip::Mean(img).As<double>() == 3.0);
        FV_CHECK(!SeriesValues().image().IsForged() && SeriesValues().vector().empty());
    });

    return fv::test::report();
}
