// The Cut Lines plugin as a user meets it: drawing and editing lines on the
// image, the panel's list and plot, the marker, the data series and the
// remote API. Offscreen.

#include "testing.h"
#include "panel_fixture.h"
#include "CutLine.h"

#include "fv/ui/CurveList.h"

#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QImage>
#include <QJsonArray>
#include <QLabel>
#include <QPainter>
#include <QSpinBox>
#include <QToolButton>
#include <QTreeWidget>
#include <qwt_scale_map.h>
#include <qwt_text.h>

#include <cmath>
#include <limits>

using namespace fv;
using namespace fv::plugins::cutline;
using fv::test::settle;

namespace {

constexpr int kWidth = 64, kHeight = 48;
double pixel(int x, int y) { return x + 100.0 * y; }

struct Fixture : fv::test::PanelFixture<Plugin, Panel> {
    Fixture() : PanelFixture("cutline", fv::test::makeImage(kWidth, kHeight, pixel)) {}

    /// Turns the tool on and draws a line.
    void draw(QPointF from, QPointF to, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        toolActions[0]->setChecked(true);
        drag(from, to, modifiers);
    }
    QJsonArray lines() { return json().value("lines").toArray(); }
    bool isLine(int i, double x0, double y0, double x1, double y1) {
        const QJsonObject l = lines().at(i).toObject();
        return l["x0"].toDouble() == x0 && l["y0"].toDouble() == y0 && l["x1"].toDouble() == x1 &&
               l["y1"].toDouble() == y1;
    }
    int selected() { return json().value("selected").toInt(-99); }
    QTreeWidget* list() const { return panel->findChild<QTreeWidget*>(); }
    QToolButton* button(const QString& text) const {
        for (auto* b : panel->findChildren<QToolButton*>())
            if (b->text() == text) return b;
        return nullptr;
    }
    bool infoHas(const QString& text) const {
        for (auto* l : panel->findChildren<QLabel*>())
            if (l->text().contains(text)) return true;
        return false;
    }
};

/// Two outputs side by side, 20 x 10 each, with a gap between. Both hold
/// 1000 x (the output's number) + the pixel's place in the order read: the
/// left from its lower left corner, the right from its upper right one.
Frame outputs() {
    Frame frame;
    for (int i = 0; i < 2; ++i) {
        Layer l;
        l.name = i == 0 ? "left" : "right";
        l.document = fv::test::makeImage(20, 10, [i](int x, int y) {
            return 1000.0 * (i + 1) + (i == 0 ? x + 20 * y : (19 - x) + 20 * (9 - y));
        });
        l.toFrame = Affine2D::translation(i * 25.0, 0.0);
        l.scan = ScanOrder{i == 1, i == 1, false};
        frame.layers().push_back(std::move(l));
    }
    return frame;
}

/// The centre of what differs between two pictures; NaN if nothing does.
QPointF changedAt(const QImage& a, const QImage& b) {
    double sx = 0, sy = 0, n = 0;
    for (int y = 0; y < a.height(); ++y)
        for (int x = 0; x < a.width(); ++x)
            if (a.pixel(x, y) != b.pixel(x, y)) sx += x, sy += y, ++n;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    return n > 0 ? QPointF(sx / n, sy / n) : QPointF(nan, nan);
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    const fv::test::IsolatedSettings settings;

    fv::test::run("model: names, colours, widths and the selection", [] {
        Model m;
        for (int i = 0; i < 8; ++i) m.add({});
        FV_CHECK(m.line(0)->name == "cut1" && m.line(7)->name == "cut8");
        FV_CHECK(m.line(0)->color != m.line(1)->color);
        FV_CHECK(m.line(0)->color != m.line(6)->color && m.line(0)->color == m.line(7)->color);   // seven colours, then again
        FV_CHECK(!m.line(8) && !m.line(-1));

        CutLine l = *m.line(2);
        l.width = 4;
        m.set(2, l);
        FV_CHECK(m.line(2)->width == 5);   // odd: centred on a pixel
        l.width = 0;
        m.set(2, l);
        FV_CHECK(m.line(2)->width == 1);

        m.select(3);
        m.remove(1);   // one before it: the same line stays selected
        FV_CHECK(m.selected() == 2 && m.line(2)->name == "cut4");
        m.remove(4);   // one after it
        FV_CHECK(m.selected() == 2);
        m.remove(2);
        FV_CHECK(m.selected() == -1);
        m.select(99);
        FV_CHECK(m.selected() == -1);
        m.clear();
        FV_CHECK(m.lines().empty());
        FV_CHECK(m.line(m.add({}))->name == "cut9");   // names are not used again
    });

    fv::test::run("the panel opens once a line is finished, not under the mouse", [] {
        Fixture f;
        using fv::test::mouse;
        f.toolActions[0]->setChecked(true);
        mouse(f.canvas(), QEvent::MouseButtonPress, f.screen({10, 5}));
        mouse(f.canvas(), QEvent::MouseMove, f.screen({15, 5}));
        QApplication::processEvents();
        FV_CHECK(f.lines().size() == 1 && !f.dock->isVisible());
        mouse(f.canvas(), QEvent::MouseMove, f.screen({20, 5}));
        mouse(f.canvas(), QEvent::MouseButtonRelease, f.screen({20, 5}));
        FV_CHECK(f.dock->isVisible() && f.isLine(0, 10, 5, 20, 5));
    });

    fv::test::run("drawing a line plots its profile", [] {
        Fixture f;
        FV_CHECK(!f.dock->isVisible());
        FV_CHECK(f.toolActions.size() == 1 && f.toolActions[0]->shortcut() == QKeySequence(Qt::Key_L));
        FV_CHECK(f.dock->toggleViewAction()->shortcut() == QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_L));
        f.draw({10.2, 5.3}, {19.8, 4.9});
        FV_CHECK(f.isLine(0, 10, 5, 20, 5));   // ends on pixel centres
        FV_CHECK(f.dock->isVisible());         // the first line shows the panel
        FV_CHECK(!f.toolActions[0]->isChecked());   // one line per activation
        FV_CHECK(f.selected() == 0);

        const auto r = f.call();
        const auto d = fv::test::array(r, "cut1.distance"), v = fv::test::array(r, "cut1.value"),
                   x = fv::test::array(r, "cut1.x"), y = fv::test::array(r, "cut1.y");
        FV_CHECK(d.size() == 11 && v.size() == 11 && x.size() == 11 && y.size() == 11);
        for (std::size_t i = 0; i < v.size(); ++i) {
            FV_CHECK_NEAR(d[i], double(i), 1e-9);
            FV_CHECK_NEAR(v[i], pixel(10 + int(i), 5), 1e-6);
            FV_CHECK_NEAR(x[i], 10.0 + double(i), 1e-9);
            FV_CHECK_NEAR(y[i], 5.0, 1e-9);
        }
        const auto& curves = f.curves();
        FV_CHECK(curves.size() == 1);
        FV_CHECK(curves[0].series.size() == 11 && curves[0].series.at(3) == 3.0 && curves[0].series.values[3] == pixel(13, 5));
        FV_CHECK(f.infoHas("cut1, test.fits: (10, 5)") && f.infoHas("11 samples (11 with data)"));

        // Closed by the user, it comes back for a new line only.
        f.dock->hide();
        f.drag({15, 5}, {15, 9});   // moves it
        FV_CHECK(!f.dock->isVisible());
        f.draw({30, 20}, {40, 20});
        FV_CHECK(f.dock->isVisible());
    });

    fv::test::run("Ctrl keeps a line straight; a click draws none", [] {
        Fixture f;
        f.draw({10, 10}, {30, 13}, Qt::ControlModifier);
        FV_CHECK(f.isLine(0, 10, 10, 30, 10));
        f.draw({40, 10}, {42, 30}, Qt::ControlModifier);
        FV_CHECK(f.isLine(1, 40, 10, 40, 30));
        f.draw({20, 30}, {20, 30});
        FV_CHECK(f.lines().size() == 2);
        FV_CHECK(f.toolActions[0]->isChecked());   // still to draw one
    });

    fv::test::run("editing a line on the image", [] {
        Fixture f;
        f.draw({10, 10}, {30, 10});
        f.drag({30, 10}, {35, 20});   // an end
        FV_CHECK(f.isLine(0, 10, 10, 35, 20));
        f.drag({10, 10}, {5, 8});     // the start
        FV_CHECK(f.isLine(0, 5, 8, 35, 20));
        f.drag({20, 14}, {25, 24});   // the line itself: moved as it is
        FV_CHECK(f.isLine(0, 10, 18, 40, 30));
        FV_CHECK_NEAR(fv::test::array(f.call(), "cut1.value").front(), pixel(10, 18), 1e-6);

        // Escape puts it back, and drops one being drawn.
        using fv::test::mouse;
        mouse(f.canvas(), QEvent::MouseButtonPress, f.screen({40, 30}));
        mouse(f.canvas(), QEvent::MouseMove, f.screen({50, 40}));
        FV_CHECK(f.isLine(0, 10, 18, 50, 40));
        fv::test::key(f.canvas(), Qt::Key_Escape);
        mouse(f.canvas(), QEvent::MouseButtonRelease, f.screen({50, 40}));
        FV_CHECK(f.isLine(0, 10, 18, 40, 30));
        f.toolActions[0]->setChecked(true);
        mouse(f.canvas(), QEvent::MouseButtonPress, f.screen({5, 40}));
        mouse(f.canvas(), QEvent::MouseMove, f.screen({15, 40}));
        FV_CHECK(f.lines().size() == 2);
        fv::test::key(f.canvas(), Qt::Key_Escape);
        mouse(f.canvas(), QEvent::MouseButtonRelease, f.screen({15, 40}));
        FV_CHECK(f.lines().size() == 1);
        f.toolActions[0]->setChecked(false);
    });

    fv::test::run("selecting and deleting on the image", [] {
        Fixture f;
        f.draw({10, 10}, {30, 10});
        f.draw({10, 30}, {30, 30});
        FV_CHECK(f.selected() == 1);
        f.drag({20, 10}, {20, 10});   // a click on the other
        FV_CHECK(f.selected() == 0 && f.isLine(0, 10, 10, 30, 10));
        f.drag({50, 20}, {50, 20});   // and on nothing
        FV_CHECK(f.selected() == -1);
        fv::test::key(f.canvas(), Qt::Key_Delete);
        FV_CHECK(f.lines().size() == 2);   // nothing selected
        f.drag({20, 10}, {20, 10});
        fv::test::key(f.canvas(), Qt::Key_Delete);
        FV_CHECK(f.lines().size() == 1 && f.lines()[0].toObject()["name"] == "cut2");
        FV_CHECK(f.curves().size() == 1);
    });

    fv::test::run("the panel's list and controls", [] {
        Fixture f;
        f.draw({10, 10}, {30, 10});
        f.draw({10, 30}, {30, 30});
        FV_CHECK(f.list()->topLevelItemCount() == 2 && f.list()->topLevelItem(1)->text(0) == "cut2");
        FV_CHECK(f.curves()[1].selected && !f.curves()[0].selected);
        f.list()->setCurrentItem(f.list()->topLevelItem(0));
        FV_CHECK(f.selected() == 0);
        FV_CHECK(f.curves()[0].selected && !f.curves()[1].selected);

        f.list()->topLevelItem(0)->setCheckState(2, Qt::Unchecked);
        FV_CHECK(!f.curves()[0].visible && f.curves()[1].visible);
        FV_CHECK(f.lines()[0].toObject()["in_plot"] == false && f.lines()[0].toObject()["on_image"] == true);
        f.list()->topLevelItem(0)->setCheckState(1, Qt::Unchecked);
        FV_CHECK(f.lines()[0].toObject()["on_image"] == false);
        f.drag({50, 20}, {50, 20});
        f.drag({20, 10}, {20, 10});
        FV_CHECK(f.selected() == -1);   // hidden on the image: not to be grabbed there

        // Width and how the band is combined: rows 29 to 31, then the median
        // of five, whose values are symmetric about the line.
        f.list()->setCurrentItem(f.list()->topLevelItem(1));
        auto* width = f.panel->findChild<QSpinBox*>();
        auto* reduce = f.panel->findChild<QComboBox*>();
        width->setValue(2);
        FV_CHECK(width->value() == 3 && f.lines()[1].toObject()["width"] == 3);
        FV_CHECK_NEAR(fv::test::array(f.call(), "cut2.value")[0], pixel(10, 30), 1e-3);
        reduce->setCurrentIndex(1);
        FV_CHECK(f.lines()[1].toObject()["reduce"] == "median");
        FV_CHECK(f.lines()[0].toObject()["width"] == 1);

        f.button("Delete")->click();
        FV_CHECK(f.lines().size() == 1);
        FV_CHECK(!width->isEnabled() && !f.button("Delete")->isEnabled() && f.button("Delete All")->isEnabled());
        f.button("Delete All")->click();
        FV_CHECK(f.lines().isEmpty() && f.curves().empty() && !f.button("Delete All")->isEnabled());
    });

    fv::test::run("several lines at once", [] {
        Fixture f;
        for (int y : {5, 10, 15, 20, 25}) f.draw({10, double(y)}, {30, double(y)});
        const auto item = [&](int i) { return f.list()->topLevelItem(i); };
        f.list()->setCurrentItem(item(1));
        item(3)->setSelected(true);
        FV_CHECK(f.curves()[1].selected && !f.curves()[2].selected && f.curves()[3].selected);
        f.panel->findChild<QSpinBox*>()->setValue(5);   // for both
        FV_CHECK(f.lines().at(1).toObject()["width"] == 5 && f.lines().at(3).toObject()["width"] == 5);
        FV_CHECK(f.lines().at(2).toObject()["width"] == 1);
        FV_CHECK(item(1)->isSelected() && item(3)->isSelected());
        f.button("Delete")->click();
        FV_CHECK(f.lines().size() == 3 && f.isLine(1, 10, 15, 30, 15) && f.selected() == -1);
        FV_CHECK(f.list()->selectedItems().isEmpty());

        // The same from the image, and with the list's own key.
        f.list()->selectAll();
        FV_CHECK(f.selected() >= 0);
        item(0)->setSelected(false);
        fv::test::key(f.canvas(), Qt::Key_Delete);
        FV_CHECK(f.lines().size() == 1 && f.isLine(0, 10, 5, 30, 5));
        f.draw({10, 40}, {30, 40});
        f.list()->selectAll();
        emit static_cast<ui::CurveList*>(f.list())->deleteRequested();
        FV_CHECK(f.lines().isEmpty());
    });

    fv::test::run("mean and median across the band, and pixels without data", [] {
        Fixture f;
        const double nan = std::numeric_limits<double>::quiet_NaN();
        f.view->setDocument(fv::test::makeImage(kWidth, kHeight, [&](int x, int y) {
            return x == 15 ? nan : y == 11 ? 90.0 : 0.0;
        }));
        f.draw({10, 10}, {20, 10});
        auto* width = f.panel->findChild<QSpinBox*>();
        width->setValue(3);
        FV_CHECK_NEAR(fv::test::array(f.call(), "cut1.value")[0], 30.0, 1e-4);
        f.panel->findChild<QComboBox*>()->setCurrentIndex(1);
        const auto v = fv::test::array(f.call(), "cut1.value");
        FV_CHECK_NEAR(v[0], 0.0, 1e-9);
        FV_CHECK(v.size() == 11 && std::isnan(v[5]));
        settle();
        FV_CHECK(f.curves()[0].series.size() == 11 && std::isnan(f.curves()[0].series.values[5]));   // a gap in the plot
        FV_CHECK(f.infoHas("11 samples (10 with data)"));
    });

    fv::test::run("profiles follow the image", [] {
        Fixture f;
        f.draw({10, 5}, {20, 5});
        f.view->setDocument(fv::test::makeImage(kWidth, kHeight, [](int x, int y) { return -pixel(x, y); }));
        settle();
        FV_CHECK(f.curves()[0].series.values[0] == -pixel(10, 5));
        FV_CHECK(f.isLine(0, 10, 5, 20, 5));
    });

    fv::test::run("lines as data series", [] {
        Fixture f;
        f.draw({10, 5}, {20, 5});
        f.draw({10, 9}, {20, 9});
        FV_CHECK(f.host->seriesList().size() == 2);
        const auto s = f.host->series("cutline:cut2");
        FV_CHECK(s && s->size() == 11 && s->equalStep() == 1.0);
        FV_CHECK(s && s->at(4) == 4.0 && s->values[4] == pixel(14, 9));
        FV_CHECK(s && s->title == "Cut line cut2, test.fits" && s->x.label() == "distance along line [px]");

        QString asked;
        QObject::connect(f.host.get(), &ui::PluginHost::seriesRequested, f.panel, [&](const QString& id) { asked = id; });
        for (QAction* a : f.panel->findChildren<QAction*>())
            if (a->text() == "FFT of Selected Line") a->trigger();
        FV_CHECK(asked == "cutline:cut2");

        fv::test::key(f.canvas(), Qt::Key_Delete);
        settle();
        FV_CHECK(!f.host->series("cutline:cut2") && f.host->series("cutline:cut1"));
    });

    fv::test::run("copying the profiles plotted", [] {
        Fixture f;
        FV_CHECK(!f.button("Copy")->isEnabled() && !f.button("Export…")->isEnabled());
        FV_CHECK(f.plot()->axisTitle(QwtAxis::XBottom).text() == "distance along line [px]");
        f.draw({10, 5}, {20, 5});
        f.draw({10, 9}, {14, 9});
        f.button("Copy")->click();
        QStringList rows = QApplication::clipboard()->text().split('\n', Qt::SkipEmptyParts);
        FV_CHECK(rows.size() == 1 + 11 + 5 && rows.value(0) == "curve\tdistance along line [px]\tvalue");
        FV_CHECK(rows.value(12).startsWith("Cut line cut2, test.fits\t0\t"));
        f.list()->topLevelItem(0)->setCheckState(2, Qt::Unchecked);   // only what is plotted
        f.button("Copy")->click();
        rows = QApplication::clipboard()->text().split('\n', Qt::SkipEmptyParts);
        FV_CHECK(rows.size() == 6 && rows.value(0) == "distance along line [px]\tvalue");
        f.list()->topLevelItem(1)->setCheckState(2, Qt::Unchecked);
        FV_CHECK(!f.button("Copy")->isEnabled());
    });

    fv::test::run("the same place in another layer's scan order", [] {
        Layer a, b;
        a.document = fv::test::makeImage(20, 10, pixel);
        b.document = fv::test::makeImage(10, 20, pixel);
        b.toFrame = Affine2D::translation(100, 0);
        const auto at = [&](double x, double y) { return sameScanPlace(a, b).apply(x, y); };
        FV_CHECK(at(3, 2) == std::pair(103.0, 2.0));   // unknown: from pixel (0, 0)
        b.scan = ScanOrder{true, false, false};
        FV_CHECK(at(3, 2) == std::pair(106.0, 2.0));
        b.scan = ScanOrder{true, true, true};   // along y, from the top right
        FV_CHECK(at(3, 2) == std::pair(107.0, 16.0));
        a.scan = b.scan;
        a.toFrame = Affine2D{-1, 0, 0, 1, 50, 0};   // drawn mirrored: x = 50 - pixel
        const auto [x, y] = sameScanPlace(a, a).apply(33, 4);
        FV_CHECK(x == 33 && y == 4);
        FV_CHECK(sameScanPlace(b, a).apply(at(33, 4).first, at(33, 4).second) == std::pair(33.0, 4.0));
        FV_CHECK(scanMap(a).apply(19, 9) == std::pair(0.0, 0.0) && scanMap(a).apply(19, 8) == std::pair(1.0, 0.0));
    });

    fv::test::run("a line on every layer", [] {
        Fixture f;
        f.view->setFrame(outputs());
        settle();
        f.draw({2, 3}, {12, 3});
        auto* every = f.panel->findChildren<QCheckBox*>().at(0);
        auto* colours = f.panel->findChildren<QCheckBox*>().at(1);
        FV_CHECK(!colours->isEnabled() && every->isEnabled() && !every->isChecked() && f.curves().size() == 1);
        every->setChecked(true);
        settle();

        // Mirrored to the other corner, and so the same pixels in the order read.
        QJsonObject line = f.lines().at(0).toObject();
        QJsonArray copies = line["copies"].toArray();
        FV_CHECK(line["layer"] == "left" && copies.size() == 1 && copies[0].toObject()["layer"] == "right");
        FV_CHECK(copies[0].toObject()["x0"] == 42 && copies[0].toObject()["y0"] == 6 && copies[0].toObject()["x1"] == 32);
        FV_CHECK(f.curves().size() == 2 && f.curves()[1].visible);

        // One colour, or one for each layer.
        const auto swatch = [&](int copy) {
            QTreeWidgetItem* row = f.list()->topLevelItem(0);
            return (copy < 0 ? row : row->child(copy))->icon(0).pixmap(12, 12).toImage();
        };
        FV_CHECK(colours->isEnabled() && f.curves()[0].color == f.curves()[1].color && swatch(0) == swatch(-1));
        colours->setChecked(true);
        settle();
        FV_CHECK(f.curves()[0].color != f.curves()[1].color && swatch(0) != swatch(-1));
        FV_CHECK(f.lines().at(0).toObject()["color_by_layer"] == true);
        colours->setChecked(false);
        settle();
        FV_CHECK(f.curves()[0].color == f.curves()[1].color && swatch(0) == swatch(-1));
        for (std::size_t i = 0; i < 11; ++i) {
            FV_CHECK(f.curves()[0].series.values[i] == 1000 + 2 + double(i) + 60);
            FV_CHECK(f.curves()[1].series.values[i] == f.curves()[0].series.values[i] + 1000);
        }
        FV_CHECK(f.curves()[0].series.title == "Cut line cut1, left, test.fits" && f.curves()[1].series.title == "Cut line cut1, right, test.fits");
        FV_CHECK(fv::test::array(f.call(), "cut1.copy0.value").size() == 11);
        FV_CHECK(f.infoHas("drawn on left"));
        FV_CHECK(f.host->seriesList().size() == 2 && f.host->series("cutline:cut1:right")->values[0] == 2062);

        // Drawn from the other side; a line running off its layer reads no neighbour.
        f.drag({12, 3}, {30, 3});
        settle();
        FV_CHECK(f.curves()[0].series.size() == 29 && std::isnan(f.curves()[0].series.values[28]));
        FV_CHECK(f.curves()[1].series.values[17] == 2079 && std::isnan(f.curves()[1].series.values[28]));

        // The list: a copy can be left out, and stays so on another image.
        QTreeWidgetItem* item = f.list()->topLevelItem(0);
        FV_CHECK(item->childCount() == 1 && item->child(0)->text(0) == "right" && item->isExpanded());
        f.list()->setCurrentItem(item->child(0));
        FV_CHECK(f.selected() == 0 && f.curves()[1].selected && !f.curves()[0].selected && f.infoHas("cut1, right"));
        item->child(0)->setCheckState(2, Qt::Unchecked);
        settle();
        FV_CHECK(f.curves()[0].visible && !f.curves()[1].visible);
        f.view->setFrame(outputs());
        settle();
        FV_CHECK(!f.curves()[1].visible && f.curves()[1].series.size() == 29);
        item->child(0)->setCheckState(2, Qt::Checked);
        settle();

        // Hidden layers have none; on one image there is nothing to repeat.
        f.view->setLayerVisible(1, false);
        settle();
        FV_CHECK(f.curves().size() == 1 && item->childCount() == 0 && f.host->seriesList().size() == 1);
        FV_CHECK(f.infoHas("no other layer"));
        f.view->setLayerVisible(1, true);
        settle();
        FV_CHECK(f.curves().size() == 2);

        // On the image: a click on a copy selects its line.
        f.drag({50, 9}, {50, 9});
        FV_CHECK(f.selected() == -1);
        f.drag({35, 6}, {35, 6});
        FV_CHECK(f.selected() == 0);
        every->setChecked(false);
        settle();
        FV_CHECK(f.curves().size() == 1 && f.lines().at(0).toObject()["copies"].toArray().isEmpty());
    });

    fv::test::run("Grey Others greys the other lines on the image", [] {
        using Parts = std::set<Tool::Index>;
        Fixture f;
        f.view->setFrame(outputs());
        settle();
        f.draw({2, 3}, {12, 3});
        f.panel->findChildren<QCheckBox*>().at(0)->setChecked(true);
        settle();
        f.draw({2, 6}, {12, 6});
        auto* tool = f.plugin.findChild<Tool*>();
        FV_CHECK(f.lines().size() == 2 && !tool->standOut());
        f.button("Grey Others")->click();
        FV_CHECK(tool->standOut() == Parts({{1, -1}}));

        // A line with its copies, on the image as in the plot; or one copy.
        f.list()->setCurrentItem(f.list()->topLevelItem(0));
        FV_CHECK(tool->standOut() == Parts({{0, -1}, {0, 0}}));
        FV_CHECK(f.curves()[0].selected && f.curves()[1].selected && !f.curves()[2].selected);
        f.list()->setCurrentItem(f.list()->topLevelItem(0)->child(0));
        FV_CHECK(tool->standOut() == Parts({{0, 0}}));

        f.hideBehindTab();
        FV_CHECK(!tool->standOut());
        f.dock->raise();
        settle();
        FV_CHECK(tool->standOut().has_value());
        f.dock->setFloating(true);
        settle();
        FV_CHECK(tool->standOut().has_value());
        f.dock->hide();
        FV_CHECK(!tool->standOut());
        f.dock->show();
        settle();
        f.list()->clearSelection();   // none: none greyed
        settle();
        FV_CHECK(!tool->standOut());
        f.button("Grey Others")->click();
    });

    fv::test::run("closing the window while lines are greyed", [] {
        ui::SeriesPlot::setGreyOthers(true);
        {
            Fixture f;
            f.draw({2, 3}, {12, 3});
            f.draw({2, 6}, {12, 6});
            FV_CHECK(f.plugin.findChild<Tool*>()->standOut().has_value());
        }
        ui::SeriesPlot::setGreyOthers(false);
    });

    fv::test::run("copies become lines of their own", [] {
        Model m;
        CutLine l;
        l.everyLayer = l.layerColors = true;
        l.width = 3;
        m.add(l);
        Copy c;
        c.key = c.name = "right";
        c.p0 = {1, 2};
        c.p1 = {3, 4};
        c.color = Qt::red;
        FV_CHECK(m.setPlaces(0, {}, false, "left", {c}));
        FV_CHECK(!m.setPlaces(0, {}, false, "left", {c}));   // the same layers
        m.separate(0);
        FV_CHECK(m.lines().size() == 2 && !m.line(0)->everyLayer && m.line(0)->copies.empty());
        FV_CHECK(m.line(1)->p1 == QPointF(3, 4) && m.line(1)->width == 3 && m.line(1)->color == QColor(Qt::red));

        l.layerColors = false;   // all in one colour: apart now
        m.add(l);
        c.color = m.line(2)->color;
        m.setPlaces(2, {}, false, "left", {c});
        m.separate(2);
        FV_CHECK(m.lines().size() == 4 && m.line(3)->color != m.line(2)->color);
    });

    fv::test::run("hovering the plot marks the place on the image", [] {
        Model model;
        Tool tool(&model);
        Panel panel(&model, &tool);
        panel.resize(900, 400);
        panel.show();
        CutLine l;
        l.p0 = {20, 30};
        l.p1 = {120, 30};
        model.add(l);
        model.select(0);
        // Not QwtPlot: with a static Qwt (Windows), this program's is not the library's.
        auto* plot = panel.findChild<ui::SeriesPlot*>();
        plot->setAxisScale(QwtAxis::XBottom, 0, 100);
        plot->replot();
        settle();
        QwtScaleMap map;   // one picture pixel per frame pixel
        map.setPaintInterval(0, 200);
        map.setScaleInterval(0, 200);
        const auto picture = [&] {
            QImage image(200, 200, QImage::Format_ARGB32);
            image.fill(Qt::gray);
            QPainter painter(&image);
            tool.draw(&painter, map, map);
            return image;
        };
        const QImage plain = picture();
        const auto hover = [&](double distance) {
            const double x = plot->canvasMap(QwtAxis::XBottom).transform(distance);
            fv::test::mouse(plot->canvas(), QEvent::MouseMove, {x, 20}, Qt::NoButton);
            return changedAt(plain, picture());
        };
        FV_CHECK_NEAR(hover(25).x(), 45, 1.5);
        FV_CHECK_NEAR(hover(25).y(), 30, 1.5);
        FV_CHECK_NEAR(hover(75).x(), 95, 1.5);
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(plot->canvas(), &leave);
        FV_CHECK(std::isnan(changedAt(plain, picture()).x()));

        // Every line plotted is marked, at the same distance and in its colour, whichever is selected.
        l.p0 = {10, 50};
        l.p1 = {10, 100};   // half as long
        model.add(l);
        model.select(-1);
        plot->setAxisScale(QwtAxis::XBottom, 0, 100);
        plot->replot();
        settle();
        hover(25);
        FV_CHECK(tool.markers().size() == 2);
        FV_CHECK_NEAR(tool.markers()[0].at.x(), 45, 1);
        FV_CHECK_NEAR(tool.markers()[1].at.y(), 75, 1);
        FV_CHECK(tool.markers()[0].color == model.line(0)->color && tool.markers()[1].color == model.line(1)->color);
        hover(75);   // past the end of the short one
        FV_CHECK(tool.markers().size() == 1 && tool.markers()[0].at.y() == 30);
        CutLine off = *model.line(0);
        off.inPlot = false;
        model.set(0, off);
        plot->setAxisScale(QwtAxis::XBottom, 0, 100);
        plot->replot();
        hover(25);
        FV_CHECK(tool.markers().size() == 1 && tool.markers()[0].at.x() == 10);
        QApplication::sendEvent(plot->canvas(), &leave);
        FV_CHECK(tool.markers().empty());
    });

    fv::test::run("the lines go with the current view, and stay drawn on the other", [] {
        Fixture f;
        FV_CHECK(!f.plugin.findChild<Tool*>()->snapshot({}));   // nothing to leave
        f.draw({10, 5}, {20, 5});
        const std::unique_ptr<ui::CanvasTool> left(f.plugin.findChild<Tool*>()->snapshot({}));
        FV_CHECK(left != nullptr);
        ui::ImageView other;
        other.resize(700, 500);
        other.setDocument(fv::test::makeImage(kWidth, kHeight, [](int, int) { return 7.0; }));
        other.show();
        f.host->setImageView(&other);
        settle();
        FV_CHECK(f.plugin.findChild<Tool*>()->canvas() == other.canvas());
        FV_CHECK(f.curves()[0].series.values[0] == 7);
        f.host->setImageView(f.view);
        settle();
        FV_CHECK(f.curves()[0].series.values[0] == pixel(10, 5));
    });

    fv::test::run("a line kept to targets, whichever is shown", [] {
        const auto flat = [](double v) { return fv::test::makeImage(kWidth, kHeight, [v](int x, int) { return v + x; }); };
        Fixture f;
        f.open("raw", flat(100));
        f.open("corrected", flat(0));
        f.show("raw");
        f.draw({10, 5}, {20, 5});
        FV_CHECK(f.curves().size() == 1 && f.curves()[0].series.title == "Cut line cut1, raw");
        FV_CHECK(f.list()->topLevelItem(0)->text(3) == "raw" && f.list()->topLevelItem(0)->font(3).italic());

        // It follows the view until it is kept to targets.
        f.show("corrected");
        FV_CHECK(f.curves()[0].series.values[0] == 10 && f.curves()[0].series.title == "Cut line cut1, corrected");
        f.keepTo("raw");
        FV_CHECK(f.curves().size() == 1 && f.curves()[0].series.values[0] == 110);
        FV_CHECK(!f.list()->topLevelItem(0)->font(3).italic());
        f.keepTo("corrected");
        FV_CHECK(f.curves().size() == 2 && f.curves()[0].series.values[0] == 110 && f.curves()[1].series.values[0] == 10);
        FV_CHECK(f.curves()[1].series.title == "Cut line cut1, corrected" && f.curves()[0].color != f.curves()[1].color);
        f.show("raw");
        FV_CHECK(f.curves()[0].series.values[0] == 110 && f.curves()[1].series.values[0] == 10);

        // Moved: on both, at the same pixels.
        f.drag({15, 5}, {17, 9});
        FV_CHECK(f.isLine(0, 12, 9, 22, 9));
        FV_CHECK(f.curves()[0].series.values[0] == 112 && f.curves()[1].series.values[0] == 12);
        FV_CHECK(f.host->series("cutline:cut1:@corrected")->values[0] == 12.0);
        const QJsonObject line = f.lines().at(0).toObject(), copy = line["copies"].toArray().at(0).toObject();
        FV_CHECK(line["target"] == "raw" && copy["target"] == "corrected" && line["targets"].toArray().size() == 2);

        // New pixels of the one not shown.
        f.open("corrected", flat(500));
        FV_CHECK(f.curves()[1].series.values[0] == 512 && f.curves()[0].series.values[0] == 112);

        // Unticking the first leaves the other.
        f.keepTo("raw", false);
        FV_CHECK(f.curves().size() == 1 && f.curves()[0].series.values[0] == 512);
        f.keepTo("");
        FV_CHECK(f.curves()[0].series.values[0] == 112 && f.lines().at(0).toObject()["targets"].toArray().isEmpty());
    });

    fv::test::run("a closed target's last profile stays", [] {
        const auto flat = [](double v) { return fv::test::makeImage(kWidth, kHeight, [v](int, int) { return v; }); };
        Fixture f;
        f.open("a", flat(1));
        f.open("b", flat(2));
        f.show("a");
        f.draw({10, 5}, {20, 5});
        f.keepTo("a");
        f.keepTo("b");
        f.close("b");
        f.dock->show();
        FV_CHECK(f.curves().size() == 2 && f.curves()[1].series.values.size() == 11 && f.curves()[1].series.values[0] == 2);
        FV_CHECK(f.curves()[1].series.title == "Cut line cut1, b (closed)");
        FV_CHECK(f.list()->topLevelItem(0)->child(0)->text(3) == "b (closed)");
        // The first one closed, then unticked with the other closed: its profile is not lost.
        f.show("a");
        f.keepTo("a", false);
        FV_CHECK(f.curves().size() == 1 && f.curves()[0].series.values[0] == 2 && f.infoHas("last profile"));
        // One of its name opened again is measured again; a renamed one stays the line's.
        f.open("b", flat(7));
        FV_CHECK(f.curves()[0].series.values[0] == 7 && f.curves()[0].series.title == "Cut line cut1, b");
        f.rename("b", "c");
        FV_CHECK(f.curves()[0].series.title == "Cut line cut1, c" && f.curves()[0].series.values[0] == 7);
    });

    fv::test::run("on every layer of several targets", [] {
        Fixture f;
        for (const char* name : {"a", "b"}) {
            f.targets[name].frame = outputs();
            f.targets[name].revision = 1;
        }
        f.show("a");
        f.draw({2, 3}, {12, 3});
        f.keepTo("a");
        f.keepTo("b");
        f.panel->findChildren<QCheckBox*>().at(0)->setChecked(true);
        settle();
        FV_CHECK(f.curves().size() == 4);   // two layers of each
        FV_CHECK(f.curves()[1].series.title == "Cut line cut1, right, a" && f.curves()[2].series.title == "Cut line cut1, left, b");
        FV_CHECK(f.curves()[3].series.title == "Cut line cut1, right, b" && f.curves()[3].series.values[4] == f.curves()[1].series.values[4]);
        FV_CHECK(f.curves()[3].color == f.curves()[2].color && f.curves()[1].color == f.curves()[0].color);
        const Tool* tool = f.plugin.findChild<Tool*>();
        Model& model = *f.plugin.findChild<Model*>();
        FV_CHECK(tool->parts(*model.line(0)).size() == 2);   // of the one shown
        model.separate(0);
        settle();
        FV_CHECK(model.lines().size() == 4 && model.line(3)->targets == std::vector<QString>{"b"});
        FV_CHECK(f.curves().size() == 4 && f.curves()[3].series.values.size() == 11);
    });

    fv::test::run("a view draws only the lines measured on its target", [] {
        const auto flat = [](double v) { return fv::test::makeImage(kWidth, kHeight, [v](int, int) { return v; }); };
        Fixture f;
        f.open("a", flat(1));
        f.open("b", flat(2));
        f.show("a");
        f.draw({10, 5}, {20, 5});
        const Tool& tool = *f.plugin.findChild<Tool*>();
        const auto drawn = [&](const QString& target) {
            return std::unique_ptr<ui::CanvasTool>(tool.snapshot(target)) != nullptr;
        };
        FV_CHECK(drawn("a") && !drawn("b"));   // it follows the current view, on a
        f.keepTo("b");
        const CutLine& line = *f.plugin.findChild<Model*>()->line(0);
        FV_CHECK(!drawn("a") && drawn("b") && tool.parts(line).empty());
        // Not drawn here, it is not picked up here either.
        f.drag({15, 5}, {17, 9});
        FV_CHECK(f.isLine(0, 10, 5, 20, 5));
        f.show("b");
        FV_CHECK(tool.parts(line).size() == 1);
        f.keepTo("a");
        FV_CHECK(drawn("a") && drawn("b"));
        // In the colour of that target's curve.
        FV_CHECK(partsOn(line, "a", false).at(0).color == f.curves()[1].color);
        FV_CHECK(partsOn(line, "b", true).at(0).color == f.curves()[0].color);
    });

    return fv::test::report();
}
