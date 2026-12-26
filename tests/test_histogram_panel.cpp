// The Histogram plugin as a user meets it: what is counted, the bins, the
// plot, fits, copying, the data series and the remote API. Offscreen.

#include "fv/core/Roi.h"
#include "testing.h"
#include "panel_fixture.h"
#include "Histogram.h"

#include "fv/core/remote/RemoteServer.h"
#include "fv/ui/CurveList.h"

#include <QTimer>
#include <QColorDialog>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QJsonArray>
#include <QLabel>
#include <QPen>
#include <QTreeWidget>
#include <QSpinBox>
#include <QToolButton>
#include <qwt_plot_marker.h>
#include <qwt_scale_div.h>

#include <cmath>
#include <numbers>
#include <numeric>
#include <random>

using namespace fv;
using namespace fv::plugins::histogram;
using fv::remote::RemoteError;
using fv::test::array;
using fv::test::settle;

namespace {

/// Ten columns' values 0 to 9, over and over: 1000 pixels of each.
double steps(int x, int) { return x % 10; }

/// Gaussian noise, the same on every platform.
std::shared_ptr<ImageDocument> noise(double mean, double sigma) {
    std::mt19937 random(7);
    const auto uniform = [&] { return (double(random()) + 1.0) / 4294967297.0; };
    return fv::test::makeImage(100, 100, [&](int, int) {
        const double r = std::sqrt(-2.0 * std::log(uniform()));
        return mean + sigma * r * std::cos(2.0 * std::numbers::pi * uniform());
    });
}

struct Fixture : fv::test::PanelFixture<Plugin, Panel> {
    explicit Fixture(std::shared_ptr<ImageDocument> image = fv::test::makeImage(100, 100, steps), bool show = true)
        : PanelFixture("histogram", std::move(image)) {
        if (show) dock->show();
        settle();
    }
    std::vector<double> counts(const QJsonObject& params = {}) { return array(call(params), "counts"); }
    /// The counts' curve or the fit's; null if it is not shown.
    const ui::PlotCurve* curve(bool fit) const {
        for (const ui::PlotCurve& c : curves())
            if ((c.style != ui::CurveStyle::Steps) == fit && c.visible) return &c;
        return nullptr;
    }
    QComboBox* combo(const QString& item) const {
        for (auto* c : panel->findChildren<QComboBox*>())
            if (c->findText(item) >= 0) return c;
        return nullptr;
    }
    /// Picks an entry as the user does.
    void pick(const QString& item) {
        QComboBox* c = combo(item);
        c->setCurrentIndex(c->findText(item));
        emit c->activated(c->currentIndex());
        settle();
    }
    QTreeWidget* list() const { return panel->findChild<QTreeWidget*>(); }
    QTreeWidgetItem* item(const QString& name) const {
        for (int i = 0; i < list()->topLevelItemCount(); ++i)
            if (list()->topLevelItem(i)->text(0) == name) return list()->topLevelItem(i);
        return nullptr;
    }
    void tick(const QString& name, bool on = true) {
        item(name)->setCheckState(1, on ? Qt::Checked : Qt::Unchecked);
        settle();
    }
    QToolButton* button(const QString& text) const {
        for (auto* b : panel->findChildren<QToolButton*>())
            if (b->text() == text) return b;
        return nullptr;
    }
    bool labelHas(const QString& text) const {
        for (auto* l : panel->findChildren<QLabel*>())
            if (l->isVisible() && l->text().contains(text)) return true;
        return false;
    }
    /// The dashed lines at the display levels.
    std::vector<double> levelMarkers() const {
        std::vector<double> x;
        for (QwtPlotItem* item : plot()->itemList(QwtPlotItem::Rtti_PlotMarker)) {
            const auto* m = static_cast<QwtPlotMarker*>(item);
            if (m->isVisible() && m->linePen().style() == Qt::DashLine) x.push_back(m->xValue());
        }
        return x;
    }
    Region roi(const std::string& name, double x0, double x1) const {
        Region r;
        r.name = name;
        r.xMin = x0;
        r.xMax = x1;
        r.yMin = -0.5;
        r.yMax = 99.5;
        return r;
    }
};

double sum(const std::vector<double>& v) { return std::accumulate(v.begin(), v.end(), 0.0); }

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    const fv::test::IsolatedSettings settings;

    fv::test::run("the panel, its counts and its plot", [] {
        Fixture f;
        FV_CHECK(f.toolActions.size() == 1 && f.toolActions[0]->shortcut() == QKeySequence(Qt::Key_H));
        const auto r = f.call({{"bins", "integer"}});
        const auto edges = array(r, "edges"), counts = array(r, "counts");
        FV_CHECK(edges.size() == 11 && counts.size() == 10);
        FV_CHECK_NEAR(edges.front(), -0.5, 1e-9);
        FV_CHECK_NEAR(edges.back(), 9.5, 1e-9);
        for (double c : counts) FV_CHECK(c == 1000);
        const QJsonObject j = f.json();
        FV_CHECK(j["total"] == 10000 && j["source"] == "image" && j["target"] == "test.fits");
        FV_CHECK(j["bin_rule"] == "integer" && j["bins"] == 10 && j["range"] == "data" && j["log"] == true);
        FV_CHECK(j["error"].toString().isEmpty());
        settle();
        FV_CHECK(f.curve(false)->series.size() == 10 && f.curve(false)->series.values[0] == 1000);
        FV_CHECK(!f.curve(true));
        FV_CHECK(f.labelHas("10000 values, 0 below and 0 above"));
    });

    fv::test::run("bins: a count, a width and the rules", [] {
        Fixture f;
        FV_CHECK(f.counts({{"bins", 5}}).size() == 5 && f.json()["bin_rule"] == "count");
        const auto wide = array(f.call({{"bin_width", 3.0}}), "edges");
        FV_CHECK_NEAR(wide[1] - wide[0], 3.0, 1e-9);
        FV_CHECK(sum(f.counts()) == 10000);
        for (const char* rule : {"fd", "scott", "doane", "sturges", "rice", "sqrt", "entropy"}) {
            FV_CHECK(sum(f.counts({{"bins", rule}})) == 10000);
            FV_CHECK(f.json()["bin_rule"] == rule);
        }
        f.json({{"entropy_m", 3.0}});
        FV_CHECK(f.json()["bin_rule"] == "entropy" && f.json()["entropy_m"] == 3.0);
        FV_CHECK(f.json({{"bins", 0}})["bin_rule"] == "fd");   // automatic
    });

    fv::test::run("the range of values", [] {
        Fixture f;
        QJsonObject j = f.json({{"bins", "integer"}, {"low", 2.0}, {"high", 5.0}});
        FV_CHECK(j["range"] == "manual" && j["low"] == 1.5 && j["high"] == 5.5);   // whole integer bins
        FV_CHECK(j["below"] == 2000 && j["above"] == 4000 && j["total"] == 10000);
        f.json({{"range", "data"}});
        FV_CHECK(f.json()["below"] == 0);
        // One end alone: the other from the range shown.
        j = f.json({{"high", 7.0}});
        FV_CHECK(j["range"] == "manual" && j["high"] == 7.5 && j["above"] == 2000 && j["below"] == 0);

        f.view->setLevels({3.0, 6.0});
        settle();
        j = f.json({{"range", "levels"}});
        FV_CHECK(j["low"] == 2.5 && j["high"] == 6.5 && j["below"] == 3000);
        f.view->setLevels({1.0, 6.0});   // and it follows them
        settle();
        FV_CHECK(f.json()["below"] == 1000);
        const auto markers = f.levelMarkers();
        FV_CHECK(markers.size() == 2 && markers[0] == 1.0 && markers[1] == 6.0);
    });

    fv::test::run("what is counted: an ROI or the visible area", [] {
        Fixture f;
        f.rois = {f.roi("left", -0.5, 4.5)};
        f.host->notifyRoisChanged();
        FV_CHECK(f.item("ROI left") != nullptr);
        QJsonObject j = f.json({{"source", "left"}, {"bins", "integer"}});
        FV_CHECK(j["source"] == "roi:left" && j["total"] == 500 && j["bins"] == 5);
        f.rois = {f.roi("left", -0.5, 1.5)};
        f.host->notifyRoisChanged();
        settle();
        FV_CHECK(f.json()["total"] == 200);
        f.rois.clear();
        f.host->notifyRoisChanged();
        settle();
        FV_CHECK(f.json()["error"].toString().contains("left") && f.counts().empty());
        FV_CHECK(f.item("ROI left (gone)") != nullptr);

        FV_CHECK(f.json({{"source", "view"}})["total"] == 10000);
        f.view->canvas()->setViewRect(QRectF(QPointF(20, 20), QPointF(40, 40)));
        settle(250);   // it waits for the view to rest
        const QRectF seen = f.view->canvas()->viewRect();   // widened or cut to the window's shape
        FV_CHECK(seen.width() * seen.height() < 1000);
        FV_CHECK_NEAR(f.json()["total"].toDouble(), seen.width() * seen.height(), seen.width() + seen.height() + 1);
    });

    fv::test::run("several histograms in the list", [] {
        Fixture f;
        f.json({{"bins", "integer"}});
        f.rois = {f.roi("left", -0.5, 4.5), f.roi("right", 4.5, 9.5)};
        f.rois[1].style.color = Rgba{255, 80, 200, 255};
        f.host->notifyRoisChanged();
        settle();
        FV_CHECK(f.list()->topLevelItemCount() == 4 && f.curves().size() == 1);
        FV_CHECK(f.item("Whole image")->checkState(1) == Qt::Checked && f.item("ROI left")->checkState(1) == Qt::Unchecked);
        f.tick("ROI left");
        f.tick("ROI right");
        FV_CHECK(f.curves().size() == 3 && f.curves()[1].series.values.vector() == std::vector<double>(5, 100));
        FV_CHECK(f.curves()[1].series.at(0) == 0.0 && f.curves()[2].series.at(0) == 5.0);
        FV_CHECK(f.curves()[0].color != f.curves()[1].color && f.curves()[1].color != f.curves()[2].color);
        FV_CHECK(f.curves()[0].selected && f.json()["source"] == "image");

        // Selecting one makes it the main one: described and fitted.
        f.list()->setCurrentItem(f.item("ROI right"));
        settle();
        FV_CHECK(f.curves()[2].selected && !f.curves()[0].selected);
        FV_CHECK(f.json()["source"] == "roi:right" && f.json()["total"] == 500 && f.labelHas("ROI right: 500 values"));
        FV_CHECK(f.host->series("histogram")->at(0) == 5.0);

        // Each is offered by itself, and follows its ROI.
        FV_CHECK(f.host->series("histogram:roi:left")->at(0) == 0.0);
        f.rois[0] = f.roi("left", -0.5, 1.5);
        f.host->notifyRoisChanged();
        settle();
        FV_CHECK(f.curves()[1].series.size() == 2 && f.json()["source"] == "roi:right");

        f.button("Copy")->click();
        const QStringList rows = QApplication::clipboard()->text().split('\n', Qt::SkipEmptyParts);
        FV_CHECK(rows.size() == 3 + 1 + 10 + 2 + 5);
        FV_CHECK(rows.value(3) == "source\tlow\thigh\tcount" && rows.value(14) == "roi:left\t-0.5\t0.5\t100");

        // Both ROIs' histograms deleted at once: the ROIs, the image and the view stay.
        f.list()->selectAll();
        f.button("Delete")->click();
        settle();
        FV_CHECK(f.list()->topLevelItemCount() == 2 && f.curves().size() == 1 && f.rois.size() == 2);
        FV_CHECK(f.json()["source"] == "image" && !f.button("Delete")->isEnabled());
        FV_CHECK(!f.host->series("histogram:roi:left"));
        f.host->notifyRoisChanged();   // and it stays off the list
        FV_CHECK(!f.item("ROI left"));
        f.json({{"source", "left"}});   // until it is asked for
        FV_CHECK(f.item("ROI left") && f.item("ROI left")->checkState(1) == Qt::Checked);

        f.tick("Whole image", false);
        FV_CHECK(f.curves().size() == 1 && f.curves()[0].series.size() == 2);
        f.tick("ROI left", false);
        FV_CHECK(f.curves().empty() && f.labelHas("not plotted"));
    });

    fv::test::run("an ROI and its histogram have one colour", [] {
        Fixture f;
        f.json({{"bins", "integer"}});
        f.rois = {f.roi("left", -0.5, 4.5), f.roi("right", 4.5, 9.5)};
        f.rois[0].style.color = Rgba{10, 20, 30, 255};
        f.rois[1].style.color = Rgba{40, 50, 60, 255};
        f.host->notifyRoisChanged();
        f.tick("ROI left");
        f.tick("ROI right");
        FV_CHECK(f.curves()[1].color == QColor(10, 20, 30) && f.curves()[2].color == QColor(40, 50, 60));

        // Recoloured on the image: the histogram follows, and is not computed again.
        int told = 0;
        QObject::connect(f.host.get(), &ui::PluginHost::seriesChanged, f.panel,
                         [&](const QString& id) { told += id == "histogram:roi:left"; });
        f.host->setRoiColor("left", QColor(1, 2, 3));
        settle();
        FV_CHECK(f.curves()[1].color == QColor(1, 2, 3) && f.curves()[2].color == QColor(40, 50, 60));
        FV_CHECK(told == 0);
        f.rois[0].xMax = 1.5;   // moved: it is
        f.host->notifyRoisChanged();
        settle();
        FV_CHECK(told > 0 && f.curves()[1].series.size() == 2);

        // Recoloured in the list, with the whole image: both ROIs follow.
        const QColor before = f.curves()[0].color;
        f.tick("Visible area");
        const QColor view = f.curves()[1].color;
        f.tick("Visible area", false);
        FV_CHECK(view != before);
        for (const Rgba& c : roiColors()) FV_CHECK(QColor(c.r, c.g, c.b) != view && QColor(c.r, c.g, c.b) != before);
        f.list()->selectAll();
        QTimer::singleShot(0, f.panel, [] {
            auto* dialog = qobject_cast<QColorDialog*>(QApplication::activeModalWidget());
            FV_CHECK(dialog != nullptr);
            if (!dialog) return;
            dialog->setCurrentColor(QColor(200, 100, 50));
            dialog->accept();
        });
        emit f.list()->itemDoubleClicked(f.item("ROI left"), 0);
        settle();
        for (const ui::PlotCurve& c : f.curves()) FV_CHECK(c.color == QColor(200, 100, 50) && c.color != before);
        for (const Region& r : f.rois) FV_CHECK((r.style.color == Rgba{200, 100, 50, 255}));
    });

    fv::test::run("Grey Others greys the other ROIs on the image", [] {
        using Names = std::set<std::string>;
        Fixture f;
        f.rois = {f.roi("left", -0.5, 4.5), f.roi("middle", 1.5, 6.5), f.roi("right", 4.5, 9.5)};
        for (Region& r : f.rois) r.source = kRoiSource;
        f.host->notifyRoisChanged();
        ui::CanvasView* canvas = f.view->canvas();
        f.list()->setCurrentItem(f.item("ROI left"));
        settle();
        FV_CHECK(canvas->greyRois().empty());
        f.button("Grey Others")->click();
        FV_CHECK((canvas->greyRois() == Names{"middle", "right"}));
        f.item("ROI right")->setSelected(true);
        FV_CHECK((canvas->greyRois() == Names{"middle"}));
        f.list()->setCurrentItem(f.item("Whole image"));   // no ROI stands out
        settle();
        FV_CHECK(canvas->greyRois().empty());
        f.list()->setCurrentItem(f.item("ROI right"));
        settle();
        FV_CHECK((canvas->greyRois() == Names{"left", "middle"}));
        FV_CHECK(f.rois[0].style.color == RegionStyle{}.color);   // it keeps its colour

        // Only while the panel can be seen: docked in front, or in its own window.
        f.hideBehindTab();
        FV_CHECK(canvas->greyRois().empty());
        f.dock->raise();
        settle();
        FV_CHECK(canvas->greyRois().size() == 2);
        f.dock->setFloating(true);
        settle();
        FV_CHECK(canvas->greyRois().size() == 2);
        f.dock->hide();
        FV_CHECK(canvas->greyRois().empty());
        f.dock->show();
        settle();
        FV_CHECK(canvas->greyRois().size() == 2);
        f.button("Grey Others")->click();
        FV_CHECK(canvas->greyRois().empty());
    });

    fv::test::run("densities compare areas of different sizes", [] {
        Fixture f;   // the same values in the whole image and in a tenth of its rows
        Region part = f.roi("part", -0.5, 99.5);
        part.yMax = 9.5;
        f.rois = {part};
        f.host->notifyRoisChanged();
        f.json({{"bins", "integer"}});
        f.tick("ROI part");
        FV_CHECK(f.curves()[0].series.values[3] == 1000 && f.curves()[1].series.values[3] == 100);
        int told = 0;
        QObject::connect(f.host.get(), &ui::PluginHost::seriesChanged, f.panel,
                         [&](const QString& id) { told += id == "histogram:roi:part"; });
        for (auto* box : f.panel->findChildren<QCheckBox*>())
            if (box->text() == "Density") box->setChecked(true);
        FV_CHECK(told == 1 && f.host->series("histogram:roi:part")->y.label() == "density");
        for (const ui::PlotCurve& c : f.curves()) FV_CHECK_NEAR(c.series.values[3], 0.1, 1e-12);
        const auto counts = f.counts();
        FV_CHECK(f.json()["density"] == true && counts[3] == 1000);   // Python's stay counts
        f.button("Copy")->click();
        const QStringList rows = QApplication::clipboard()->text().split('\n', Qt::SkipEmptyParts);
        FV_CHECK(rows.value(2) == "source\tlow\thigh\tcount\tdensity");
        FV_CHECK_NEAR(rows.value(3).section('\t', 4).toDouble(), 0.1, 1e-12);

        f.json({{"bin_width", 3.0}});   // per unit of value, whatever the bins
        settle();
        FV_CHECK_NEAR(f.curves()[0].series.values[0], 0.1, 1e-12);
        f.json({{"bins", "integer"}, {"low", 2.0}, {"high", 5.0}});   // and the range
        settle();
        FV_CHECK_NEAR(f.curves()[0].series.values[1], 0.1, 1e-12);
        f.json({{"range", "data"}, {"cumulative", true}});
        settle();
        for (const ui::PlotCurve& c : f.curves()) FV_CHECK_NEAR(c.series.values[9], 1.0, 1e-12);
        FV_CHECK_THROWS(f.call({{"density", 1}}), RemoteError);
    });

    fv::test::run("a fit is drawn to match densities", [] {
        Fixture f(noise(100, 5));
        const QJsonObject fit = f.json({{"bins", "integer"}, {"fit", "gauss"}})["fit"].toObject();
        settle();
        const auto peak = [](const ui::PlotCurve* c) {
            return *std::max_element(c->series.values.vector().begin(), c->series.values.vector().end());
        };
        const double before = peak(f.curve(true));
        const QJsonObject after = f.json({{"density", true}});
        settle();
        FV_CHECK_NEAR(peak(f.curve(true)), before / 10000, 1e-9);   // bins of 1
        FV_CHECK(after["fit"].toObject() == fit);
    });

    fv::test::run("a fit belongs to the selected histogram", [] {
        Fixture f(noise(100, 5));
        f.rois = {f.roi("part", -0.5, 49.5)};
        f.host->notifyRoisChanged();
        f.json({{"bins", "integer"}, {"fit", "gauss"}});
        settle();
        FV_CHECK(f.curve(true) && f.curve(true)->alone);
        const auto area = [&] { return f.json()["fit"].toObject()["values"].toObject().begin().value().toDouble(); };
        const double whole = area();
        f.tick("ROI part");
        f.list()->setCurrentItem(f.item("ROI part"));
        settle();
        FV_CHECK(f.json()["total"] == 5000 && area() < 0.7 * whole);
        f.tick("ROI part", false);   // its fit goes with it
        FV_CHECK(!f.curve(true) && f.curve(false));
    });

    fv::test::run("the count axis and cumulative counts", [] {
        Fixture f(fv::test::makeImage(100, 100, [](int x, int) { return x < 50 ? 0.0 : 4.0; }));
        f.json({{"bins", "integer"}});
        settle();
        FV_CHECK(f.curve(false)->series.values[1] == 0.0);
        const auto foot = [&] { return f.plot()->axisScaleDiv(QwtAxis::YLeft).lowerBound(); };
        FV_CHECK(f.plot()->logY() && foot() > 0.0 && foot() < 5000.0);   // the counts stand clear of the empty bins
        f.json({{"log", false}});
        settle();
        FV_CHECK(!f.plot()->logY() && foot() <= 0.0);
        const auto c = f.counts({{"cumulative", true}});
        FV_CHECK(c.size() == 5 && c[0] == 5000 && c[3] == 5000 && c[4] == 10000);
        FV_CHECK(f.json()["cumulative"] == true);
    });

    fv::test::run("the panel's controls", [] {
        Fixture f;
        f.pick("One per integer");
        FV_CHECK(f.json()["bin_rule"] == "integer");
        f.pick("Fixed count");   // from the bins shown
        FV_CHECK(f.json()["bin_rule"] == "count" && f.json()["bins"] == 10);
        auto* bins = f.panel->findChild<QSpinBox*>();
        FV_CHECK(bins->isVisible() && bins->value() == 10);
        bins->setValue(20);
        emit bins->editingFinished();
        FV_CHECK(f.json()["bins"] == 20);
        f.pick("Fixed width");
        FV_CHECK_NEAR(f.json()["bin_width"].toDouble(), 9.0 / 20, 1e-6);
        FV_CHECK(!bins->isVisible());
        f.pick("Manual");   // from the range shown
        FV_CHECK(f.json()["low"] == 0.0 && f.json()["high"] == 9.0);
        for (auto* box : f.panel->findChildren<QCheckBox*>()) box->toggle();
        FV_CHECK(f.json()["log"] == false && f.json()["cumulative"] == true);
        // Settings from Python show in the controls.
        f.json({{"bins", 12}, {"cumulative", false}});
        FV_CHECK(bins->isVisible() && bins->value() == 12);
    });

    fv::test::run("a hidden panel counts only when asked", [] {
        Fixture f(fv::test::makeImage(100, 100, steps), false);
        FV_CHECK(!f.panel->isVisible());
        int told = 0;
        QObject::connect(f.host.get(), &ui::PluginHost::seriesChanged, f.panel,
                         [&](const QString& id) { told += id == "histogram"; });
        f.view->setDocument(fv::test::makeImage(100, 100, [](int, int y) { return y < 25 ? 1.0 : 2.0; }));
        settle();
        FV_CHECK(told > 0);
        FV_CHECK(f.panel->shownResult().histogram.counts.empty());
        f.json({{"bins", "integer"}});
        const auto s = f.host->series("histogram");
        FV_CHECK(s && s->at(0) == 1.0 && s->at(1) == 2.0 && s->values.vector() == std::vector<double>({2500, 7500}));
        FV_CHECK(s && s->title == "Histogram (image, test.fits)" && s->y.label() == "count");
    });

    fv::test::run("copying", [] {
        Fixture f;
        f.json({{"bins", "integer"}});
        for (auto* b : f.panel->findChildren<QToolButton*>())
            if (b->text() == "Copy") b->click();
        const QStringList rows = QApplication::clipboard()->text().split('\n', Qt::SkipEmptyParts);
        FV_CHECK(rows.size() == 12);
        FV_CHECK(rows.value(0).startsWith("# source image, target test.fits, plane 0") && rows.value(0).contains("total 10000"));
        FV_CHECK(rows.value(1) == "low\thigh\tcount" && rows.value(2) == "-0.5\t0.5\t1000");
    });

    fv::test::run("settings it refuses, changing nothing", [] {
        Fixture f;
        const QJsonObject before = f.json({{"bins", 8}});
        const QList<QJsonObject> refused{{{"bins", 0.5}},     {{"bins", "count"}},      {{"bins", "lots"}},
                                         {{"bin_width", 0}},  {{"entropy_m", 0.5}},     {{"range", "all"}},
                                         {{"low", "x"}},      {{"log", 1}},             {{"source", 3}},
                                         {{"colour", "red"}}, {{"fit", "nonsense"}},    {{"fit_range", QJsonArray{5, 1}}},
                                         {{"statistic", "x"}}, {{"params", QJsonObject{{"nonsense", 1}}}}};
        for (const QJsonObject& params : refused) FV_CHECK_THROWS(f.call(params), RemoteError);
        FV_CHECK(f.json() == before);
    });

    fv::test::run("fits: the result, the curve and refitting", [] {
        Fixture f(noise(100, 5));
        auto r = f.call({{"bins", "integer"}, {"fit", "gauss"}});
        QJsonObject fit = f.json()["fit"].toObject();
        FV_CHECK(fit["model"] == "gauss" && fit["converged"] == true);
        const auto value = [&](const char* name) { return fit["values"].toObject()[name].toDouble(); };
        FV_CHECK(f.panel->fitResult().has_value());
        const auto& names = f.panel->fitResult()->names;
        FV_CHECK(std::find(names.begin(), names.end(), "mu") != names.end() &&
                 std::find(names.begin(), names.end(), "sigma") != names.end());
        FV_CHECK_NEAR(value("mu"), 100, 0.3);
        FV_CHECK_NEAR(value("sigma"), 5, 0.3);
        FV_CHECK(!array(r, "fit_x").empty() && array(r, "fit_x").size() == array(r, "fit_y").size());
        FV_CHECK(array(r, "fit_covariance").size() == names.size() * names.size());
        FV_CHECK(f.curve(true) && f.curve(true)->series.size() > 10 && !f.curve(true)->scalesAxes);

        f.view->setDocument(noise(200, 8));   // fitted again
        settle();
        fit = f.json()["fit"].toObject();
        FV_CHECK_NEAR(value("mu"), 200, 0.5);
        f.json({{"auto_refit", false}});
        f.view->setDocument(noise(300, 8));   // or marked out of date
        settle();
        FV_CHECK(f.panel->fitStale() && f.labelHas("out of date"));
        f.panel->runFit();
        FV_CHECK(!f.panel->fitStale());

        FV_CHECK(f.json({{"cumulative", true}, {"fit", true}})["fit_error"].toString().contains("Cumulative"));
        FV_CHECK(!f.curve(true));
        const QJsonObject cleared = f.json({{"cumulative", false}, {"fit", false}, {"auto_refit", true}});
        FV_CHECK(!cleared.contains("fit") && !cleared.contains("fit_error") && !f.panel->fitShown());
    });

    fv::test::run("fits: a range, and parameters held", [] {
        Fixture f(noise(100, 5));
        const QJsonObject held{{"mu", QJsonObject{{"value", 101.0}, {"fixed", true}}}};
        QJsonObject fit = f.json({{"bins", "integer"}, {"fit", "gauss"}, {"fit_range", QJsonArray{90, 110}},
                                  {"params", held}})["fit"].toObject();
        FV_CHECK(fit["values"].toObject()["mu"] == 101.0 && fit["fixed"].toObject()["mu"] == true);
        FV_CHECK(fit["low"].toDouble() >= 89.0 && fit["high"].toDouble() <= 111.0);
        f.view->setLevels({95.0, 105.0});
        f.json({{"fit_range", "levels"}});
        FV_CHECK(f.panel->fitSettings().range == FitRangeValue(95.0, 105.0));

        // Picked on the plot, in either order.
        f.panel->setPicking(true);
        for (double x : {108.0, 92.0}) {
            const QPointF at(f.plot()->canvasMap(QwtAxis::XBottom).transform(x), 30);
            fv::test::mouse(f.plot()->canvas(), QEvent::MouseButtonPress, at);
            fv::test::mouse(f.plot()->canvas(), QEvent::MouseButtonRelease, at);
        }
        FV_CHECK(f.panel->fitSettings().range.has_value());
        const FitRangeValue picked = f.panel->fitSettings().range.value_or(FitRangeValue{});
        FV_CHECK_NEAR(picked.first, 92, 0.5);
        FV_CHECK_NEAR(picked.second, 108, 0.5);
        f.json({{"fit_range", QJsonValue()}, {"params", QJsonValue()}, {"fit", false}});
        FV_CHECK(!f.panel->fitSettings().range && f.panel->fitSettings().specs().empty());
    });

    fv::test::run("fit choices are kept: the model everywhere, the range with the image", [] {
        FitSettings s;
        s.model = "gauss";
        s.statistic = FitStatistic::LeastSquares;
        s.integrate = true;
        s.autoRefit = false;
        s.range = FitRangeValue{1.5, 2.5};
        s.parameters["gauss"]["mu"].value = 2.0;
        s.parameters["gauss"]["mu"].fixed = true;
        const FitSettings back = FitSettings::fromJson(s.toJson(), {});
        FV_CHECK(back.toJson() == s.toJson() && back.integrate && !back.autoRefit && back.range == s.range);
        FV_CHECK(back.specs().at("mu").fixed);

        {
            Fixture f;
            f.entry = "hdu:1";
            f.json({{"statistic", "least_squares"}, {"fit_range", QJsonArray{1, 5}}});
            f.entry = "hdu:2";
            f.host->notifyShownEntryChanged();
            f.json({{"fit_range", QJsonArray{2, 6}}});
            f.entry = "hdu:1";
            f.host->notifyShownEntryChanged();
            FV_CHECK(f.panel->fitSettings().range == FitRangeValue(1.0, 5.0));
        }
        Fixture again;
        FV_CHECK(again.panel->fitSettings().statistic == FitStatistic::LeastSquares);
        FV_CHECK(!again.panel->fitSettings().range);
    });

    fv::test::run("histograms kept to targets, whichever is shown", [] {
        const auto flat = [](double v) { return fv::test::makeImage(100, 100, [v](int, int) { return v; }); };
        Fixture f;
        auto* list = f.panel->findChild<ui::CurveList*>();
        const auto row = [&](int i) { return list->topLevelItem(i)->text(0) + "|" + list->topLevelItem(i)->text(2); };
        f.open("raw", flat(100));
        f.open("corrected", flat(5));
        f.show("raw");
        FV_CHECK(row(0) == "Whole image|raw" && list->topLevelItem(0)->font(2).italic());
        f.keepTo("raw");
        FV_CHECK(list->topLevelItemCount() == 3 && row(1) == "Whole image|raw" && !list->topLevelItem(1)->font(2).italic());
        FV_CHECK(list->topLevelItem(0)->checkState(1) == Qt::Unchecked && list->topLevelItem(1)->checkState(1) == Qt::Checked);
        FV_CHECK(f.json()["kept"].toBool() && f.json()["source"] == "image");
        f.keepTo("corrected");
        FV_CHECK(f.curves().size() == 2);
        FV_CHECK(f.curves()[0].series.title == "Histogram (image, raw)" && f.curves()[1].series.title == "Histogram (image, corrected)");
        const auto middle = [&](int i) {
            const auto& edges = std::get<Series::Bins>(f.curves()[static_cast<std::size_t>(i)].series.position).edges;
            return (edges[0] + edges[edges.size() - 1]) / 2;
        };
        FV_CHECK(std::abs(middle(0) - 100) < 1 && std::abs(middle(1) - 5) < 1);
        f.show("corrected");
        FV_CHECK(row(0) == "Whole image|corrected" && f.curves().size() == 2 && std::abs(middle(0) - 100) < 1);

        // New pixels of one; the other closed; renamed.
        f.open("corrected", flat(9));
        FV_CHECK(std::abs(middle(1) - 9) < 1);
        f.close("raw");
        FV_CHECK(f.curves().size() == 2 && std::abs(middle(0) - 100) < 1 && row(1) == "Whole image|raw (closed)");
        f.rename("corrected", "best");
        FV_CHECK(row(2) == "Whole image|best" && f.curves()[1].series.title == "Histogram (image, best)");

        // None ticked: the one that follows the view is plotted again.
        f.keepTo("");
        FV_CHECK(list->topLevelItemCount() == 2 && f.curves().size() == 1 && list->topLevelItem(0)->checkState(1) == Qt::Checked);
    });

    fv::test::run("an ROI's histogram kept to another target", [] {
        Fixture f;
        auto* list = f.panel->findChild<ui::CurveList*>();
        f.open("a", fv::test::makeImage(100, 100, [](int, int) { return 1.0; }));
        f.open("b", fv::test::makeImage(100, 100, [](int x, int) { return x < 50 ? 2.0 : 3.0; }));
        f.show("a");
        f.rois.push_back(f.roi("part", 0, 9));
        f.host->notifyRoisChanged();
        settle();
        list->setCurrentItem(list->topLevelItem(2));
        f.keepTo("a");
        f.keepTo("b");
        FV_CHECK(f.curves().size() == 3);   // with the whole image's
        const auto total = [&](std::size_t i) {
            const auto& v = f.curves()[i].series.values;
            double sum = 0;
            for (std::size_t j = 0; j < v.size(); ++j) sum += v[j];
            return sum;
        };
        const double pixels = total(1);
        FV_CHECK(pixels == 1000 && total(2) == pixels);
        // Its own target not shown: its ROI is still where it was, and listed.
        f.show("b");
        FV_CHECK(f.curves().size() == 3 && total(1) == pixels && total(2) == pixels);
        FV_CHECK(list->topLevelItem(2)->text(0) == "ROI part" && list->topLevelItem(2)->text(2) == "a");
        // Delete takes one off the list.
        list->setCurrentItem(list->topLevelItem(3));
        list->clearSelection();
        list->topLevelItem(3)->setSelected(true);
        emit list->deleteRequested();
        settle();
        FV_CHECK(list->topLevelItemCount() == 3 && f.curves().size() == 2);
        f.show("a");
        FV_CHECK(list->topLevelItemCount() == 4 && list->topLevelItem(3)->text(2) == "a");
    });

    return fv::test::report();
}
