// What the Histogram, Cut Lines and Overscan plugins offer to the Plot
// panel: the plugins as built (their paths are the arguments), together in a
// small window. Offscreen.

#include "testing.h"

#include "fv/core/ImageDocument.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/ImageView.h"
#include "fv/ui/SeriesPlot.h"
#include "fv/ui/plugin/Plugin.h"
#include "fv/ui/plugin/PluginHost.h"

#include <QAction>
#include <QApplication>
#include <QDockWidget>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QMainWindow>
#include <QMouseEvent>
#include <QPluginLoader>
#include <QSettings>
#include <QTemporaryDir>
#include <QTreeWidget>

#include <map>
#include <stdexcept>

using namespace fv;

namespace {

void settle(int ms = 200) {
    QElapsedTimer t;
    t.start();
    do QApplication::processEvents(QEventLoop::AllEvents, 5);
    while (t.elapsed() < ms);
}

/// 30 columns of data and 10 of overscan, which is `bias` + the row, but for
/// one column in it far off: the median passes it by, the mean does not.
std::shared_ptr<ImageDocument> image(double bias) {
    dip::Image img({40, 20}, 1, dip::DT_SFLOAT);
    auto* p = static_cast<float*>(img.Origin());
    for (int y = 0; y < 20; ++y)
        for (int x = 0; x < 40; ++x) *p++ = static_cast<float>(x < 30 ? 1000 + x : x == 35 ? 50000 : bias + y);
    Metadata header;
    header.append({"BIASSEC", "[31:40,1:20]", ""});
    return std::make_shared<ImageDocument>(img, header);
}

QTreeWidgetItem* section(const QTreeWidget* list, const QString& name) {
    for (int i = 0; i < list->topLevelItemCount(); ++i)
        if (list->topLevelItem(i)->text(0) == name) return list->topLevelItem(i);
    return nullptr;
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QTemporaryDir settings;   // not the user's
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());

    fv::test::run("the other panels' plots are listed and followed", [&] {
        auto window = std::make_unique<QMainWindow>();
        auto* view = new ui::ImageView;
        window->setCentralWidget(view);
        window->resize(1200, 900);
        std::map<QString, QDockWidget*> docks;
        std::map<QString, QAction*> tools;
        ui::PluginHost::Backend b;
        b.addDock = [&](QDockWidget* d, Qt::DockWidgetArea area, ui::PanelGroup) {
            window->addDockWidget(area, d);
            docks[d->objectName()] = d;
        };
        b.addToolAction = [&](QAction* a) { tools[a->shortcut().toString()] = a; };
        b.displayName = [] { return QStringLiteral("test.fits"); };
        ui::PluginHost host(view, b);
        for (const QString& path : app.arguments().mid(1)) {
            auto* loader = new QPluginLoader(path, &app);
            auto* plugin = qobject_cast<ui::Plugin*>(loader->instance());
            if (!plugin) throw std::runtime_error(loader->errorString().toStdString());
            host.registerPlugin(*plugin, QFileInfo(path).baseName());
            plugin->initialize(host);
        }
        view->setDocument(image(100));
        window->show();
        QDockWidget* dock = docks.at("plotDock");
        docks.at("overscanDock")->hide();
        docks.at("histogramDock")->hide();
        dock->show();
        settle();
        auto* list = dock->findChild<QTreeWidget*>();
        auto* plot = dock->findChild<ui::SeriesPlot*>();
        FV_CHECK(list->topLevelItemCount() == 0);   // nothing to tick until the panels have made something
        view->setDocument(image(100));
        settle();
        FV_CHECK(list->topLevelItemCount() == 0);
        docks.at("histogramDock")->show();
        settle();
        FV_CHECK(list->topLevelItemCount() == 1 && section(list, "Histogram"));
        docks.at("overscanDock")->show();
        settle();
        FV_CHECK(list->topLevelItemCount() == 2 && section(list, "Overscan"));

        // Draw a cut line along row 5 of the data.
        tools.at("L")->trigger();
        QWidget* canvas = view->canvas()->canvas();
        const auto at = [&](double x, double y) {
            return QPointF(view->canvas()->canvasMap(QwtAxis::XBottom).transform(x),
                           view->canvas()->canvasMap(QwtAxis::YLeft).transform(y));
        };
        const auto mouse = [&](QEvent::Type type, QPointF p) {
            const bool up = type == QEvent::MouseButtonRelease, move = type == QEvent::MouseMove;
            QMouseEvent e(type, p, canvas->mapToGlobal(p), move ? Qt::NoButton : Qt::LeftButton,
                          up ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(canvas, &e);
        };
        mouse(QEvent::MouseButtonPress, at(2, 5));
        mouse(QEvent::MouseMove, at(6, 5));
        mouse(QEvent::MouseMove, at(12, 5));
        mouse(QEvent::MouseButtonRelease, at(12, 5));
        settle();
        FV_CHECK(list->topLevelItem(0)->text(0) == "Cut lines" && list->topLevelItem(0)->childCount() == 1);
        for (const ui::PlotCurve& c : plot->curves()) FV_CHECK(!c.visible);

        // Tick them all, with the Overscan and Histogram panels closed.
        dock->raise();
        docks.at("overscanDock")->hide();
        docks.at("histogramDock")->hide();
        for (const char* name : {"Cut lines", "Histogram", "Overscan"}) section(list, name)->child(0)->setCheckState(0, Qt::Checked);
        settle();
        const auto values = [&](int i) { return plot->curves()[static_cast<std::size_t>(i)].series.values; };
        FV_CHECK(values(0).size() == 11 && values(0)[3] == 1005);
        double counted = 0;
        const SeriesValues counts = values(1);
        for (double c : counts.vector()) counted += c;
        FV_CHECK(counted == 800);
        FV_CHECK(values(2).size() == 20 && values(2)[0] == 100 && values(2)[7] == 107);   // medians

        view->setDocument(image(200));
        settle();
        FV_CHECK(values(2).size() == 20 && values(2)[7] == 207);
        window.reset();   // the panels before the host
    });

    return fv::test::report();
}
