// The Overscan panel's plot: the measured level, what the fit left out and
// what is subtracted.

#include "testing.h"
#include "panel_fixture.h"
#include "OverscanPlugin.h"

#include "fv/core/Metadata.h"
#include "fv/ui/PlotNavigator.h"

#include <qwt_scale_div.h>
#include <qwt_text.h>

#include <cmath>

using namespace fv;
using namespace fv::plugins::overscan;
using fv::test::settle;

namespace {

/// 40 rows of 30 image and 10 overscan columns; the overscan is 100 + row / 10,
/// and far above that in row 20.
std::shared_ptr<ImageDocument> image() {
    dip::Image img({40, 40}, 1, dip::DT_SFLOAT);
    auto* p = static_cast<float*>(img.Origin());
    for (int y = 0; y < 40; ++y)
        for (int x = 0; x < 40; ++x) *p++ = static_cast<float>(x < 30 ? 500.0 : y == 20 ? 900.0 : 100.0 + y / 10.0);
    Metadata header;
    header.append({"BIASSEC", "[31:40,1:40]", ""});
    return std::make_shared<ImageDocument>(img, header);
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    const fv::test::IsolatedSettings settings;

    fv::test::run("measured, rejected and subtracted", [] {
        fv::test::PanelFixture<Plugin, Panel> f("overscan", image());
        f.dock->show();
        f.call({{"method", "polynomial"}, {"order", 1}});
        settle(300);
        const auto& c = f.curves();
        FV_CHECK(c.size() == 3 && f.plot()->legend());
        FV_CHECK(c[0].style == ui::CurveStyle::Points && c[1].style == ui::CurveStyle::Crosses &&
                 c[2].style == ui::CurveStyle::Line);
        FV_CHECK(c[0].series.size() == 39 && c[1].series.size() == 1 && c[2].series.size() == 40);
        FV_CHECK(c[1].series.at(0) == 20.0 && c[1].series.values[0] == 900.0);
        FV_CHECK_NEAR(c[0].series.values[0], 100.0, 1e-4);
        FV_CHECK_NEAR(c[2].series.values[39], 103.9, 0.05);
        FV_CHECK(f.plot()->axisTitle(QwtAxis::XBottom).text() == "row" && f.plot()->axisTitle(QwtAxis::YLeft).text() == "bias");
        // The axes suit what was measured, not what was rejected.
        FV_CHECK(!f.plot()->navigator()->zoomed() && f.plot()->axisScaleDiv(QwtAxis::YLeft).upperBound() < 110.0);

        f.view->setDocument(fv::test::makeImage(40, 40, [](int, int) { return 1.0; }));   // no overscan
        settle(300);
        for (const ui::PlotCurve& curve : f.curves()) FV_CHECK(curve.series.size() == 0);
    });

    return fv::test::report();
}
