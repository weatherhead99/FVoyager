// The Plot panel: adding, hiding, renaming, styling and removing curves, and
// what other panels offer. Offscreen.

#include "testing.h"

#include "Plot.h"

#include "fv/ui/ImageView.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDockWidget>
#include <QLabel>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QToolButton>

#include <stdexcept>

using namespace fv;
using fv::plugins::plot::Panel;

namespace {

Series series(const std::string& title, std::vector<double> values) {
    Series s;
    s.title = title;
    s.x = {"row", ""};
    s.y = {"flux", "Jy"};
    s.values = std::move(values);
    return s;
}

struct Fixture {
    QMainWindow window;
    ui::ImageView* view = new ui::ImageView;
    std::unique_ptr<ui::PluginHost> host;
    plugins::plot::Plugin plugin;
    Panel* panel = nullptr;
    QDockWidget* dock = nullptr;

    Fixture() {
        window.setCentralWidget(view);
        ui::PluginHost::Backend backend;
        backend.addDock = [this](QDockWidget* d, Qt::DockWidgetArea area, ui::PanelGroup) {
            dock = d;
            window.addDockWidget(area, d);
        };
        host = std::make_unique<ui::PluginHost>(view, backend);
        window.resize(900, 700);
        window.show();
        FV_CHECK(!host->plotSeries(series("early", {1})));   // no plugin yet
        plugin.initialize(*host);
        panel = dock->findChild<Panel*>();
    }
    QListWidget* list() const { return panel->findChild<QListWidget*>(); }
    QToolButton* button(const QString& text) const {
        for (auto* b : panel->findChildren<QToolButton*>())
            if (b->text() == text) return b;
        throw std::runtime_error("no such button");
    }
    QString info() const { return panel->findChildren<QLabel*>().last()->text(); }
    const std::vector<ui::PlotCurve>& curves() const { return panel->plot()->curves(); }
};

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);

    fv::test::run("curves are added and shown", [] {
        Fixture f;
        FV_CHECK(!f.dock->isVisible() && !f.button("Copy")->isEnabled() && f.info().startsWith("Nothing plotted"));
        FV_CHECK(f.host->plotSeries(series("one", {1, 2, 3})));
        FV_CHECK(f.dock->isVisible() && f.curves().size() == 1 && f.list()->count() == 1);
        FV_CHECK(f.host->plotSeries(series("two", {4, 5})));
        FV_CHECK(f.list()->item(1)->text() == "two" && f.list()->item(1)->isSelected() && !f.list()->item(0)->isSelected());
        FV_CHECK(f.curves()[0].color != f.curves()[1].color);
        Series wrong = series("wrong", {1, 2});
        wrong.error = {{1.0}};
        FV_CHECK_THROWS(f.host->plotSeries(wrong), std::invalid_argument);
        FV_CHECK(f.curves().size() == 2);
    });

    fv::test::run("the list changes the plot", [] {
        Fixture f;
        f.host->plotSeries(series("one", {1, 2, 3}));
        f.host->plotSeries(series("two", {4, 5}));
        f.list()->item(0)->setCheckState(Qt::Unchecked);
        f.list()->item(1)->setText("renamed");
        FV_CHECK(!f.curves()[0].visible && f.curves()[1].visible && f.curves()[1].series.title == "renamed");
        f.button("Copy")->click();
        FV_CHECK(QApplication::clipboard()->text() == "row\tflux [Jy]\n0\t4\n1\t5\n");

        auto* style = f.panel->findChild<QComboBox*>();
        style->setCurrentIndex(style->findText("Points"));
        emit style->activated(style->currentIndex());
        FV_CHECK(f.curves()[1].style == ui::CurveStyle::Points && f.curves()[0].style == ui::CurveStyle::Auto);
        f.list()->clearSelection();
        f.list()->item(0)->setSelected(true);
        FV_CHECK(style->currentText() == "Automatic");

        f.button("Remove")->click();
        FV_CHECK(f.curves().size() == 1 && f.curves()[0].series.title == "renamed" && f.list()->item(0)->isSelected());
        f.button("Remove")->click();
        FV_CHECK(f.curves().empty() && f.list()->count() == 0 && !f.button("Remove")->isEnabled());
    });

    fv::test::run("logarithmic axes and the readout", [] {
        Fixture f;
        Series s = series("ptc", {0, 25});
        s.position = Series::Points{{{10.0, 1000.0}}};
        s.x = {"signal", "ADU"};
        s.error = {{1.0, 2.0}};
        s.excluded = {false, true};
        s.details = {{{"exposures", ""}, std::vector<std::string>{"1+2", "3+4"}}};
        f.host->plotSeries(s);
        for (auto* box : f.panel->findChildren<QCheckBox*>())
            if (box->text() == "Log y") box->setChecked(true);
        FV_CHECK(f.panel->plot()->logY() && !f.panel->plot()->logX() && f.info().contains("not shown"));
        emit f.panel->plot()->pointHovered(0, 1);
        FV_CHECK(f.info() == QStringLiteral("ptc: signal = 1000 ADU, flux = 25 ± 2 Jy, exposures = 3+4, excluded"));
        emit f.panel->plot()->pointHovered(-1, -1);
        FV_CHECK(f.info().contains("not shown"));
    });

    fv::test::run("what other panels offer", [] {
        Fixture f;
        double level = 1.0;
        f.host->addSeries("cut", "Cut line 1", [&] { return series("Cut line 1", {level, level}); });
        f.host->addSeries("none", "Empty", [] { return series("Empty", {}); });
        auto* menu = f.button("Add")->menu();
        emit menu->aboutToShow();
        FV_CHECK(menu->actions().size() == 2);
        menu->actions().at(0)->trigger();
        level = 9.0;   // the curve is a copy
        f.host->notifySeriesChanged("cut");
        FV_CHECK(f.curves().size() == 1 && f.curves()[0].series.values[0] == 1.0);
        menu->actions().at(1)->trigger();
        FV_CHECK(f.curves().size() == 1 && f.info() == "Empty: no data to plot");
    });

    return fv::test::report();
}
