// The plot of 1-D data: what is drawn, logarithmic axes, the point under the
// mouse, and the curves as text. Offscreen.

#include "testing.h"

#include "fv/ui/PlotNavigator.h"
#include "fv/ui/SeriesPlot.h"

#include <QApplication>
#include <QImage>
#include <QAction>
#include <QMouseEvent>
#include <QSettings>
#include <QTemporaryDir>
#include <QWheelEvent>
#include <QStringList>
#include <qwt_legend.h>
#include <qwt_scale_div.h>
#include <qwt_scale_map.h>
#include <qwt_text.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

using namespace fv;
using fv::ui::CurveStyle;
using fv::ui::PlotCurve;
using fv::ui::SeriesPlot;

namespace {

const double kNan = std::numeric_limits<double>::quiet_NaN();
const QColor kRed(255, 0, 0), kGreen(0, 255, 0);

PlotCurve curve(std::vector<double> y, QColor color = kRed) {
    PlotCurve c;
    c.series.title = "c";
    c.series.x = {"row", ""};
    c.series.y = {"flux", "Jy"};
    c.series.values = std::move(y);
    c.color = color;
    return c;
}

PlotCurve scattered(std::vector<double> x, std::vector<double> y) {
    PlotCurve c = curve(std::move(y));
    c.series.x = {"signal", "ADU"};
    c.series.position = Series::Points{std::move(x)};
    return c;
}

struct Shown {
    SeriesPlot plot;
    Shown() {
        plot.resize(500, 300);
        plot.show();
        QApplication::processEvents();
    }
    QImage image() {
        QApplication::processEvents();
        return plot.canvas()->grab().toImage().convertToFormat(QImage::Format_RGB32);
    }
    QPoint at(double x, double y) const {
        return {static_cast<int>(plot.canvasMap(QwtAxis::XBottom).transform(x)),
                static_cast<int>(plot.canvasMap(QwtAxis::YLeft).transform(y))};
    }
    /// The colour is found within `reach` pixels of a point in the data.
    bool has(const QImage& image, double x, double y, QColor color, int reach = 2) const {
        const QPoint p = at(x, y);
        for (int dy = -reach; dy <= reach; ++dy)
            for (int dx = -reach; dx <= reach; ++dx)
                if (image.valid(p + QPoint(dx, dy)) && image.pixelColor(p + QPoint(dx, dy)) == color) return true;
        return false;
    }
    void wheel(QPointF pos, int notches, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        QWheelEvent e(pos, plot.canvas()->mapToGlobal(pos), {}, QPoint(0, 120 * notches), Qt::NoButton, modifiers,
                      Qt::NoScrollPhase, false);
        QApplication::sendEvent(plot.canvas(), &e);
    }
    void move(QPointF pos) {
        QMouseEvent e(QEvent::MouseMove, pos, plot.canvas()->mapToGlobal(pos), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(plot.canvas(), &e);
    }
};

int count(const QImage& image, QColor color) {
    int n = 0;
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x) n += image.pixelColor(x, y) == color;
    return n;
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);

    QTemporaryDir settings;   // not the user's
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());

    fv::test::run("the wheel zooms about the mouse", [] {
        Shown s;
        s.plot.setCurves({curve({0, 10, 0, 10, 0})});
        s.image();
        const auto x = [&] { return s.plot.axisScaleDiv(QwtAxis::XBottom); };
        const auto y = [&] { return s.plot.axisScaleDiv(QwtAxis::YLeft); };
        const QPointF at = s.at(3, 5);
        const double dataX = s.plot.invTransform(QwtAxis::XBottom, at.x());
        const double before = x().range(), beforeY = y().range();
        const double share = (dataX - x().lowerBound()) / before;
        s.wheel(at, 1);
        FV_CHECK(s.plot.navigator()->zoomed());
        FV_CHECK_NEAR(x().range(), 0.85 * before, 1e-9);
        FV_CHECK_NEAR(y().range(), 0.85 * beforeY, 1e-9);
        FV_CHECK_NEAR((dataX - x().lowerBound()) / x().range(), share, 1e-9);   // it stays where it was
        s.wheel(at, 1, Qt::ControlModifier);   // one axis
        FV_CHECK_NEAR(x().range(), 0.85 * 0.85 * before, 1e-9);
        FV_CHECK_NEAR(y().range(), 0.85 * beforeY, 1e-9);
        s.wheel(at, -1, Qt::ShiftModifier);
        FV_CHECK_NEAR(x().range(), 0.85 * 0.85 * before, 1e-9);
        FV_CHECK_NEAR(y().range(), beforeY, 1e-9);
        s.plot.navigator()->reset();
        FV_CHECK(!s.plot.navigator()->zoomed());

        s.plot.setCurves({curve({1, 10, 100, 1000})});
        s.plot.setLogarithmic(false, true);
        s.image();
        const double decades = std::log10(y().upperBound() / y().lowerBound());
        s.wheel(s.at(1, 30), 1);
        FV_CHECK_NEAR(std::log10(y().upperBound() / y().lowerBound()), 0.85 * decades, 1e-9);
    });

    fv::test::run("a selected curve stands out, the others grey if wished", [] {
        Shown s;
        const QColor grey(105, 105, 105);
        s.plot.setCurves({curve({5, 5, 5}), curve({2, 2, 2}, kGreen), curve({8, 8, 8}, Qt::blue)});
        s.plot.setSelected({0});
        QImage image = s.image();
        FV_CHECK(s.has(image, 0.5, 5, kRed) && s.has(image, 0.5, 2, kGreen));   // off by default
        const auto rows = [&](double y, QColor color) {
            int n = 0;
            for (int d = -4; d <= 4; ++d) n += image.pixelColor(s.at(0.5, y) + QPoint(0, d)) == color;
            return n;
        };
        FV_CHECK(rows(5, kRed) == 2 && rows(2, kGreen) == 1);

        Shown other;   // the choice is every plot's
        other.plot.greyOthersAction();
        s.plot.greyOthersAction()->setChecked(true);
        FV_CHECK(SeriesPlot::greyOthers() && other.plot.greyOthersAction()->isChecked());
        image = s.image();
        FV_CHECK(s.has(image, 0.5, 5, kRed) && s.has(image, 0.5, 2, grey) && s.has(image, 0.5, 8, grey));
        FV_CHECK(!s.has(image, 0.5, 2, kGreen));
        s.plot.setSelected({});   // none selected: all in their colours
        image = s.image();
        FV_CHECK(s.has(image, 0.5, 2, kGreen) && rows(5, kRed) == 1);

        // One hidden does not count, and what goes with no other keeps its colour.
        std::vector<PlotCurve> curves{curve({5, 5, 5}), curve({2, 2, 2}, kGreen), curve({8, 8, 8}, Qt::blue)};
        curves[0].selected = true;
        curves[0].visible = false;
        s.plot.setCurves(curves);
        image = s.image();
        FV_CHECK(s.has(image, 0.5, 2, kGreen));
        curves[0].visible = true;
        curves[2].alone = true;
        s.plot.setCurves(curves);
        image = s.image();
        FV_CHECK(s.has(image, 0.5, 2, grey) && s.has(image, 0.5, 8, Qt::blue) && rows(8, Qt::blue) == 1);
        SeriesPlot::setGreyOthers(false);
        FV_CHECK(!s.plot.greyOthersAction()->isChecked());
    });

    fv::test::run("lines, points and bins", [] {
        Shown s;
        s.plot.setCurves({curve({0, 10, 0, kNan, 0, 10})});
        QImage i = s.image();
        FV_CHECK(s.has(i, 0.5, 5, kRed) && s.has(i, 1.5, 5, kRed) && s.has(i, 4.5, 5, kRed));
        FV_CHECK(!s.has(i, 3, 0, kRed));   // a gap at the NaN
        FV_CHECK(s.plot.axisTitle(QwtAxis::XBottom).text() == "row" && s.plot.axisTitle(QwtAxis::YLeft).text() == "flux [Jy]");

        s.plot.setCurves({scattered({30, 10, 20}, {3, 1, 2})});
        i = s.image();
        FV_CHECK(s.has(i, 30, 3, kRed) && s.has(i, 20, 2, kRed) && !s.has(i, 25, 2.5, kRed));

        PlotCurve bins = curve({4, 8});
        bins.series.position = Series::Bins{{{0.0, 1.0, 5.0}}};
        s.plot.setCurves({bins});
        i = s.image();
        FV_CHECK(s.has(i, 0.5, 4, kRed) && s.has(i, 3, 8, kRed) && s.has(i, 1, 6, kRed) && !s.has(i, 0.5, 8, kRed));

        PlotCurve hidden = curve({1, 2}, kGreen);
        hidden.visible = false;
        hidden.series.y = {"other", ""};
        s.plot.setCurves({curve({1, 2}), hidden});
        FV_CHECK(count(s.image(), kGreen) == 0 && s.plot.axisTitle(QwtAxis::YLeft).text() == "flux [Jy]");
    });

    fv::test::run("a spike in a long curve stays visible", [] {
        std::vector<double> y(2'000'000, 0.0);
        y[1'234'567] = 100.0;
        y[1'234'590] = -50.0;
        Shown s;
        s.plot.setCurves({curve(std::move(y))});
        const QImage i = s.image();
        FV_CHECK(s.has(i, 1'234'567, 100, kRed) && s.has(i, 1'234'567, 50, kRed) && s.has(i, 1'234'590, -50, kRed));
        FV_CHECK(!s.has(i, 1'000'000, 50, kRed));
    });

    fv::test::run("error bars and excluded points", [] {
        PlotCurve c = scattered({10, 20, 30}, {10, 20, 30});
        c.series.error = {{5.0, 0.0, 5.0}};
        c.series.xError = {{4.0, 0.0, kNan}};
        c.series.excluded = {false, false, true};
        Shown s;
        s.plot.setCurves({c});
        const QImage i = s.image();
        FV_CHECK(s.has(i, 10, 14, kRed) && s.has(i, 10, 6, kRed) && s.has(i, 13, 10, kRed) && s.has(i, 7, 10, kRed));
        FV_CHECK(!s.has(i, 20, 23, kRed));
        FV_CHECK(!s.has(i, 30, 30, kRed, 4));                       // excluded: not in the full colour,
        FV_CHECK(i.pixelColor(s.at(30, 30)).red() > 60);            // but there
        FV_CHECK(s.plot.note().isEmpty());
        PlotCurve many = curve(std::vector<double>(20'001, 1.0));
        many.series.error = std::vector<double>(20'001, 1.0);
        s.plot.setCurves({many});
        FV_CHECK(s.plot.note().contains("error bars not shown"));
    });

    fv::test::run("logarithmic axes", [] {
        Shown s;
        s.plot.setCurves({scattered({-1, 0, 1, 100, 10000}, {5, 5, 1, 0, 1e6})});
        FV_CHECK(s.plot.note().isEmpty());
        s.plot.setLogarithmic(true, true);
        FV_CHECK(s.plot.note().contains("3") && s.plot.note().contains("not shown"));
        const QImage i = s.image();
        FV_CHECK(s.has(i, 1, 1, kRed) && s.has(i, 10000, 1e6, kRed));
        FV_CHECK(std::abs(s.at(100, 1000).x() - (s.at(1, 1).x() + s.at(10000, 1).x()) / 2) <= 1);
        s.plot.setLogarithmic(false, false);
        FV_CHECK(s.plot.note().isEmpty() && s.plot.canvasMap(QwtAxis::XBottom).s1() < 0);
        // Nothing to show at all.
        s.plot.setLogarithmic(true, true);
        s.plot.setCurves({scattered({-1}, {-1})});
        s.image();
        s.plot.setCurves({});
        s.image();
        // Empty bins on a logarithmic axis.
        PlotCurve bins = curve({100, 0, 10});
        bins.series.position = Series::Bins{{{1.0, 2.0, 3.0, 4.0}}};
        s.plot.setCurves({bins});
        FV_CHECK(s.has(s.image(), 1.5, 100, kRed) && s.has(s.image(), 3.5, 10, kRed));
    });

    fv::test::run("sticks, crosses and widths", [] {
        Shown s;
        PlotCurve c = curve({4, -2});
        c.style = CurveStyle::Sticks;
        s.plot.setCurves({c});
        QImage i = s.image();
        FV_CHECK(s.has(i, 0, 2, kRed) && s.has(i, 0, 4, kRed) && s.has(i, 1, -1, kRed) && !s.has(i, 0, -1, kRed));
        FV_CHECK(!s.has(i, 0.5, 1, kRed));   // not joined
        c.style = CurveStyle::Crosses;
        c.series.values = std::vector<double>{4, 5};
        s.plot.setCurves({c});
        i = s.image();
        FV_CHECK(i.pixelColor(s.at(0, 4)) == kRed || s.has(i, 0, 4, kRed, 1));
        FV_CHECK(!s.has(i, 0.5, 4.5, kRed));
        c.style = CurveStyle::Line;
        const auto drawn = [&](double width, Qt::PenStyle pen) {
            c.width = width;
            c.pen = pen;
            s.plot.setCurves({c});
            return count(s.image(), kRed);
        };
        const int thin = drawn(0, Qt::SolidLine);
        FV_CHECK(drawn(4, Qt::SolidLine) > 2 * thin && drawn(1, Qt::DashLine) < thin);
    });

    fv::test::run("axes, titles and the legend", [] {
        Shown s;
        PlotCurve wide = curve({-1000, 1000}, kGreen);
        wide.scalesAxes = false;
        s.plot.setCurves({curve({1, 2}), wide});
        FV_CHECK(s.plot.axisScaleDiv(QwtAxis::YLeft).upperBound() < 10.0);
        FV_CHECK(count(s.image(), kGreen) > 0);   // drawn as far as it is in view

        PlotCurve bins = curve({8, 0, 1000});
        bins.style = CurveStyle::Steps;
        s.plot.setLogarithmic(false, true);
        s.plot.setCurves({bins});
        const double foot = s.plot.axisScaleDiv(QwtAxis::YLeft).lowerBound();
        FV_CHECK(foot > 0.0 && foot <= 4.0);   // 8 stands clear of the empty bin

        s.plot.setTitlesFromCurves(false);
        s.plot.setAxisTitle(QwtAxis::XBottom, "mine");
        s.plot.setCurves({bins});
        FV_CHECK(s.plot.axisTitle(QwtAxis::XBottom).text() == "mine");

        FV_CHECK(!s.plot.legend());
        s.plot.setLegendShown(true);
        s.plot.setCurves({bins, curve({1, 2})});
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);   // the entry before
        FV_CHECK(s.plot.legend());
        // By name: with a static Qwt (Windows), this program's QwtLegendLabel is not the library's.
        const auto widgets = s.plot.legend()->findChildren<QWidget*>();
        FV_CHECK(std::count_if(widgets.begin(), widgets.end(), [](const QWidget* w) {
                     return QByteArray(w->metaObject()->className()) == "QwtLegendLabel";
                 }) == 2);
        s.plot.setLegendShown(false);
        FV_CHECK(!s.plot.legend());

        const SeriesPlot follower(nullptr, false);
        FV_CHECK(!follower.navigator());
    });

    fv::test::run("the point under the mouse", [] {
        Shown s;
        s.plot.setCurves({::curve({0, 10, 0}), ::curve({5, 5, 5}, kGreen)});
        s.plot.setPointTracking(true);
        s.image();
        int heard = 0, curve = -2;
        qsizetype point = -2;
        QObject::connect(&s.plot, &SeriesPlot::pointHovered, [&](int c, qsizetype p) {
            ++heard;
            curve = c;
            point = p;
        });
        s.move(s.at(1.1, 9));
        FV_CHECK(heard == 1 && curve == 0 && point == 1);
        s.move(s.at(1.1, 6));
        FV_CHECK(curve == 1);
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(s.plot.canvas(), &leave);
        FV_CHECK(curve == -1);

        s.plot.setCurves({scattered({10, 20, 30}, {1, 2, 3})});
        s.image();
        s.move(s.at(20, 2) + QPoint(4, 4));
        FV_CHECK(point == 1);
        s.move(s.at(15, 1.5));   // near none
        FV_CHECK(curve == -1);
        s.plot.setPointTracking(false);
        heard = 0;
        s.move(s.at(20, 2));
        FV_CHECK(heard == 0);
    });

    fv::test::run("as text", [] {
        Shown s;
        FV_CHECK(s.plot.text('\t').isEmpty());
        s.plot.setCurves({curve({1.5, kNan})});
        FV_CHECK(s.plot.text('\t') == "row\tflux [Jy]\n0\t1.5\n1\tnan\n");

        PlotCurve a = scattered({0.1, 2}, {3, 4});
        a.series.title = "a, \"b\"";
        a.series.error = {{0.5, 0.25}};
        a.series.excluded = {false, true};
        a.series.details = {{{"exposures", ""}, std::vector<std::string>{"1+2", "3+4"}}};
        PlotCurve b = curve({7});
        b.series.position = Series::Bins{{{0.0, 2.0}}};
        s.plot.setCurves({a, b});
        const QStringList lines = s.plot.text(',').split('\n');
        FV_CHECK(lines.value(0) == "curve,low,high,\"signal [ADU], row\",flux [Jy],y error,excluded,exposures");
        FV_CHECK(lines.value(1) == "\"a, \"\"b\"\"\",,,0.1,3,0.5,0,1+2");
        FV_CHECK(lines.value(2) == "\"a, \"\"b\"\"\",,,2,4,0.25,1,3+4");
        FV_CHECK(lines.value(3) == "c,0,2,1,7,,0,");
    });

    return fv::test::report();
}
