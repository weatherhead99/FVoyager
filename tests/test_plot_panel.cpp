// The Plot panel: curves sent to it, the list in sections, and following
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
#include <QMainWindow>
#include <QToolButton>
#include <QElapsedTimer>
#include <QTreeWidget>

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
        FV_CHECK(!host->plotSeries(series("early", {1}), "Tables"));   // no plugin yet
        plugin.initialize(*host);
        panel = dock->findChild<Panel*>();
    }
    QTreeWidget* list() const { return panel->findChild<QTreeWidget*>(); }
    /// Entry i of the list, not counting the headings.
    QTreeWidgetItem* item(int i) const {
        for (int s = 0; s < list()->topLevelItemCount(); ++s) {
            QTreeWidgetItem* section = list()->topLevelItem(s);
            if (i < section->childCount()) return section->child(i);
            i -= section->childCount();
        }
        throw std::runtime_error("no such entry");
    }
    void tick(int i, bool on = true) const { item(i)->setCheckState(0, on ? Qt::Checked : Qt::Unchecked); }
    /// "Cut lines: one, two; Tables: three"
    QString contents() const {
        QStringList out;
        for (int s = 0; s < list()->topLevelItemCount(); ++s) {
            QTreeWidgetItem* section = list()->topLevelItem(s);
            QStringList names;
            for (int i = 0; i < section->childCount(); ++i) names << section->child(i)->text(0);
            out << section->text(0) + ": " + names.join(", ");
        }
        return out.join("; ");
    }
    QToolButton* button(const QString& text) const {
        for (auto* b : panel->findChildren<QToolButton*>())
            if (b->text() == text) return b;
        throw std::runtime_error("no such button");
    }
    QString info() const { return panel->findChildren<QLabel*>().last()->text(); }
    const std::vector<ui::PlotCurve>& curves() const { return panel->plot()->curves(); }
};

void settle(int ms = 80) {
    QElapsedTimer t;
    t.start();
    do QApplication::processEvents(QEventLoop::AllEvents, 5);
    while (t.elapsed() < ms);
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);

    fv::test::run("curves are added and shown", [] {
        Fixture f;
        FV_CHECK(!f.dock->isVisible() && !f.button("Copy")->isEnabled() && f.info().startsWith("Nothing to plot yet"));
        FV_CHECK(f.host->plotSeries(series("one", {1, 2, 3}), "Tables"));
        FV_CHECK(f.dock->isVisible() && f.curves().size() == 1 && f.contents() == "Tables: one");
        FV_CHECK(f.host->plotSeries(series("two", {4, 5}), "Tables"));
        FV_CHECK(f.item(1)->text(0) == "two" && f.item(1)->isSelected() && !f.item(0)->isSelected());
        FV_CHECK(f.curves()[0].color != f.curves()[1].color);
        Series wrong = series("wrong", {1, 2});
        wrong.error = {{1.0}};
        FV_CHECK_THROWS(f.host->plotSeries(wrong, "Tables"), std::invalid_argument);
        FV_CHECK(f.curves().size() == 2);
    });

    fv::test::run("the list changes the plot", [] {
        Fixture f;
        f.host->plotSeries(series("one", {1, 2, 3}), "Tables");
        f.host->plotSeries(series("two", {4, 5}), "Tables");
        f.tick(0, false);
        f.item(1)->setText(0, "renamed");
        FV_CHECK(!f.curves()[0].visible && f.curves()[1].visible && f.curves()[1].series.title == "renamed");
        f.button("Copy")->click();
        FV_CHECK(QApplication::clipboard()->text() == "row\tflux [Jy]\n0\t4\n1\t5\n");

        auto* style = f.panel->findChild<QComboBox*>();
        style->setCurrentIndex(style->findText("Points"));
        emit style->activated(style->currentIndex());
        FV_CHECK(f.curves()[1].style == ui::CurveStyle::Points && f.curves()[0].style == ui::CurveStyle::Auto);
        f.list()->clearSelection();
        f.item(0)->setSelected(true);
        FV_CHECK(style->currentText() == "Automatic");

        f.button("Remove")->click();
        FV_CHECK(f.curves().size() == 1 && f.curves()[0].series.title == "renamed" && f.item(0)->isSelected());
        f.button("Remove")->click();
        FV_CHECK(f.curves().empty() && f.contents().isEmpty() && !f.button("Remove")->isEnabled());
    });

    fv::test::run("selected curves stand out", [] {
        Fixture f;
        for (const char* name : {"one", "two", "three"}) f.host->plotSeries(series(name, {1, 2, 3}), "Tables");
        FV_CHECK(f.curves()[2].selected && !f.curves()[0].selected);   // the one just added
        f.list()->clearSelection();
        f.item(0)->setSelected(true);
        f.item(1)->setSelected(true);
        FV_CHECK(f.curves()[0].selected && f.curves()[1].selected && !f.curves()[2].selected);
        f.tick(2, false);   // still so once the curves are set again
        FV_CHECK(f.curves()[0].selected && f.curves()[1].selected && !f.curves()[2].selected);
        f.button("Remove")->click();
        FV_CHECK(f.contents() == "Tables: three");
    });

    fv::test::run("logarithmic axes and the readout", [] {
        Fixture f;
        Series s = series("ptc", {0, 25});
        s.position = Series::Points{{{10.0, 1000.0}}};
        s.x = {"signal", "ADU"};
        s.error = {{1.0, 2.0}};
        s.excluded = {false, true};
        s.details = {{{"exposures", ""}, std::vector<std::string>{"1+2", "3+4"}}};
        f.host->plotSeries(s, "Tables");
        for (auto* box : f.panel->findChildren<QCheckBox*>())
            if (box->text() == "Log y") box->setChecked(true);
        FV_CHECK(f.panel->plot()->logY() && !f.panel->plot()->logX() && f.info().contains("not shown"));
        emit f.panel->plot()->pointHovered(0, 1);
        FV_CHECK(f.info() == QStringLiteral("ptc: signal = 1000 ADU, flux = 25 ± 2 Jy, exposures = 3+4, excluded"));
        emit f.panel->plot()->pointHovered(-1, -1);
        FV_CHECK(f.info().contains("not shown"));
    });

    fv::test::run("what other panels offer is listed, and followed when ticked", [] {
        Fixture f;
        f.dock->show();
        double level = 1.0;
        int reads = 0;
        const auto cut = [&] {
            ++reads;
            return series("Cut line cut1 (long)", {level, level});
        };
        f.host->addSeries("cut", "Cut line cut1", "Cut lines", cut);
        f.host->addSeries("none", "Overscan profile", "Overscan", [] { return series("", {}); });
        f.host->plotSeries(series("mine", {5, 6}), "Tables");
        FV_CHECK(f.contents() == "Cut lines: Cut line cut1; Overscan: Overscan profile; Tables: mine");
        FV_CHECK(!f.curves()[0].visible && !f.curves()[1].visible && f.curves()[2].visible);
        f.host->notifySeriesChanged("cut");
        settle();
        FV_CHECK(reads == 0);   // not until it is wanted

        f.tick(0);
        FV_CHECK(reads == 1 && f.curves()[0].visible && f.curves()[0].series.values[0] == 1.0);
        FV_CHECK(f.item(0)->text(0) == "Cut line cut1 (long)");
        FV_CHECK(f.curves()[0].color.isValid() && f.curves()[0].color != f.curves()[2].color);
        level = 9.0;
        for (int i = 0; i < 5; ++i) f.host->notifySeriesChanged("cut");   // together
        settle();
        FV_CHECK(reads == 2 && f.curves()[0].series.values[0] == 9.0);

        f.dock->hide();   // read when it is shown again
        level = 10.0;
        f.host->notifySeriesChanged("cut");
        settle();
        FV_CHECK(reads == 2);
        f.dock->show();
        settle();
        FV_CHECK(reads == 3 && f.curves()[0].series.values[0] == 10.0);

        f.tick(1);
        FV_CHECK(f.info() == "Overscan profile: no data to plot");
        f.tick(1, false);
        FV_CHECK(f.info().isEmpty());

        f.item(0)->setText(0, "left amplifier");   // a name of the user's stays
        f.host->notifySeriesChanged("cut");
        settle();
        FV_CHECK(f.item(0)->text(0) == "left amplifier");
        f.item(0)->setText(0, "");
        FV_CHECK(f.item(0)->text(0) == "Cut line cut1 (long)");

        // Another line keeps the selection and the ticks; a line deleted goes.
        f.list()->clearSelection();
        f.item(2)->setSelected(true);
        f.host->addSeries("cut2", "Cut line cut2", "Cut lines", cut);
        FV_CHECK(f.contents() == "Cut lines: Cut line cut1 (long), Cut line cut2; Overscan: Overscan profile; Tables: mine");
        FV_CHECK(f.item(3)->isSelected() && f.item(0)->checkState(0) == Qt::Checked && f.item(1)->checkState(0) == Qt::Unchecked);
        f.host->removeSeries("cut");
        FV_CHECK(f.contents() == "Cut lines: Cut line cut2; Overscan: Overscan profile; Tables: mine");
        FV_CHECK(!f.curves()[0].visible && f.item(2)->isSelected());
    });

    fv::test::run("a series not made yet is not listed", [] {
        Fixture f;
        f.dock->show();
        int reads = 0;
        bool data = true;
        f.host->addSeries("h", "Histogram", "Histogram", [&] {   // as the panels do: made or not is known once computed
            ++reads;
            f.host->setSeriesMade("h", data);
            return series("Histogram", data ? std::vector<double>{1, 2} : std::vector<double>{});
        }, false);
        f.host->notifySeriesChanged("h");
        settle();
        FV_CHECK(f.contents().isEmpty() && reads == 0 && f.info().startsWith("Nothing to plot yet"));
        FV_CHECK(f.host->seriesList().size() == 1);   // FFT can ask for it

        f.host->setSeriesMade("h", true);
        FV_CHECK(f.contents() == "Histogram: Histogram" && !f.curves()[0].visible && reads == 0);
        f.host->setSeriesMade("h", false);
        FV_CHECK(f.contents().isEmpty());

        // Ticked, it stays without data, and comes back with it.
        f.host->setSeriesMade("h", true);
        f.tick(0);
        data = false;
        f.host->notifySeriesChanged("h");
        settle();
        FV_CHECK(f.contents() == "Histogram: Histogram" && f.info() == "Histogram: no data to plot");
        data = true;
        f.host->notifySeriesChanged("h");
        settle();
        FV_CHECK(f.curves()[0].visible && f.curves()[0].series.size() == 2);
        data = false;
        f.host->notifySeriesChanged("h");
        settle();
        f.tick(0, false);   // nothing to tick again
        settle();
        FV_CHECK(f.contents().isEmpty() && f.curves().empty());
    });

    fv::test::run("a series that cannot be read says why", [] {
        Fixture f;
        f.dock->show();
        f.host->addSeries("bad", "Bad", "Cut lines", []() -> Series { throw std::runtime_error("server gone"); });
        f.tick(0);
        FV_CHECK(f.info() == "Bad: server gone" && !f.button("Copy")->isEnabled());
        f.item(0)->setSelected(true);
        f.button("Keep Copy")->click();
        FV_CHECK(f.curves().size() == 1);
    });

    fv::test::run("copies to compare with", [] {
        Fixture f;
        f.dock->show();
        double level = 1.0;
        f.host->addSeries("h", "Histogram", "Histogram", [&] { return series("Histogram", {level, level}); });
        f.item(0)->setSelected(true);
        FV_CHECK(!f.button("Remove")->isEnabled());   // the panel's own
        f.button("Keep Copy")->click();               // not ticked: read now
        FV_CHECK(f.contents() == "Histogram: Histogram, Histogram, copy");
        level = 2.0;
        f.host->notifySeriesChanged("h");
        f.tick(0);
        FV_CHECK(f.curves()[0].series.values[0] == 2.0 && f.curves()[1].series.values[0] == 1.0 && f.curves()[1].visible);
        f.list()->clearSelection();
        f.item(0)->setSelected(true);
        f.button("Keep Copy")->click();
        FV_CHECK(f.contents() == "Histogram: Histogram, Histogram, copy, Histogram, copy 2" && f.item(2)->isSelected());

        for (int i = 0; i < 3; ++i) f.item(i)->setSelected(true);
        f.button("Remove")->click();
        FV_CHECK(f.contents() == "Histogram: Histogram" && f.curves()[0].visible);
    });

    fv::test::run("a section stays collapsed until something is added to it", [] {
        Fixture f;
        f.dock->show();
        f.host->plotSeries(series("one", {1, 2}), "Tables");
        f.list()->topLevelItem(0)->setExpanded(false);
        f.host->addSeries("h", "Histogram", "Histogram", [] { return series("Histogram", {1}); });
        FV_CHECK(f.list()->topLevelItem(0)->isExpanded() && !f.list()->topLevelItem(1)->isExpanded());
        f.host->plotSeries(series("two", {1, 2}), "Tables");
        FV_CHECK(f.list()->topLevelItem(1)->isExpanded());
    });

    return fv::test::report();
}
