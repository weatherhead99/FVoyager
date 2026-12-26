// The view area (src/app/ViewArea): adding and removing views, the current
// view, the arrangements (Tiled, Tabs), detaching and attaching,
// and one levels panel for the current view. Offscreen.

#include "testing.h"
#include "ViewArea.h"
#include "fv/ui/ImageView.h"

#include <QApplication>
#include <QMouseEvent>
#include <QSettings>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabBar>
#include <QTemporaryDir>
#include <QThread>

#include <algorithm>
#include <memory>

using namespace fv;
using fv::app::ViewArea;
using fv::app::ViewPane;

namespace {

void settle() {
    for (int i = 0; i < 5; ++i) QApplication::processEvents();
}

struct Fixture {
    QWidget window;
    ViewArea* area = nullptr;
    Fixture() {
        area = new ViewArea(&window);
        window.resize(1200, 800);
        area->resize(1200, 800);
        window.show();
        area->addView(new ui::ImageView, QStringLiteral("1"));
        settle();
    }
    ViewPane* add() {
        ViewPane* pane = area->addView(new ui::ImageView, area->freeName());
        settle();
        return pane;
    }
    int visibleViews() const {
        int n = 0;
        for (ViewPane* pane : area->views())
            if (pane->isVisible()) ++n;
        return n;
    }
    QStackedWidget* levels() const { return area->findChild<QStackedWidget*>(); }
    QTabBar* tabs() const { return area->findChild<QTabBar*>(); }
};

} // namespace

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QTemporaryDir settingsDir;
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir.path());
    QCoreApplication::setOrganizationName(QStringLiteral("fvoyager-test"));
    QCoreApplication::setApplicationName(QStringLiteral("view-area"));
    using namespace fv::test;

    run("names, adding and removing", [] {
        Fixture f;
        FV_CHECK(f.area->views().size() == 1);
        FV_CHECK(f.area->current() == f.area->views().front());
        FV_CHECK(f.area->freeName() == "2");
        ViewPane* two = f.add();
        FV_CHECK(two->name() == "2");
        FV_CHECK(f.area->current()->name() == "1");   // a new view is not made current by the area
        ViewPane* three = f.add();
        FV_CHECK(f.area->removeView(two));
        FV_CHECK(f.area->freeName() == "2");   // the lowest free number
        FV_CHECK(f.area->renameView(three, "dark"));
        FV_CHECK(f.area->find("dark") == three);
        FV_CHECK(!f.area->renameView(three, "1"));   // taken
        FV_CHECK(f.area->removeView(three));
        FV_CHECK(!f.area->removeView(f.area->views().front()));   // the last view stays
    });

    run("the current view and its levels panel", [] {
        Fixture f;
        ViewPane* one = f.area->current();
        ViewPane* two = f.add();
        FV_CHECK(f.levels()->count() == 2);
        int changed = 0;
        QObject::connect(f.area, &ViewArea::currentChanged, [&changed](ViewPane*, ViewPane*) { ++changed; });
        f.area->setCurrent(two);
        FV_CHECK(changed == 1);
        FV_CHECK(f.area->current() == two);
        FV_CHECK(f.levels()->currentIndex() == 1);
        // Removing the current view makes a neighbour current.
        f.area->removeView(two);
        FV_CHECK(f.area->current() == one);
        FV_CHECK(f.levels()->count() == 1);
        FV_CHECK(f.area->neighbour(one, 1) == one);
    });

    run("tabs show one view, tiled shows all", [] {
        Fixture f;
        f.add();
        ViewPane* three = f.add();
        FV_CHECK(f.area->arrangement() == ViewArea::Arrangement::Tiled);
        f.area->setArrangement(ViewArea::Arrangement::Tabs);
        settle();
        FV_CHECK(f.visibleViews() == 1);
        f.area->setCurrent(three);
        settle();
        FV_CHECK(three->isVisible() && f.visibleViews() == 1);
        f.area->setArrangement(ViewArea::Arrangement::Tiled);
        settle();
        FV_CHECK(f.visibleViews() == 3);
        // A wide area puts three views side by side or in a 2+1 grid; a row is forced by Row.
        f.area->setTiling(ViewArea::Tiling::Row);
        settle();
        const auto splitters = f.area->findChildren<QSplitter*>();
        bool oneRowOfThree = false;
        for (QSplitter* s : splitters)
            if (s->orientation() == Qt::Horizontal && s->count() == 3) oneRowOfThree = true;
        FV_CHECK(oneRowOfThree);
        f.area->setTiling(ViewArea::Tiling::Column);
        settle();
        int rows = 0;
        for (QSplitter* s : f.area->findChildren<QSplitter*>())
            if (s->orientation() == Qt::Vertical) rows = s->count();
        FV_CHECK(rows == 3);
        FV_CHECK(f.visibleViews() == 3);
    });

    run("tabs follow the views and pick the current one", [] {
        Fixture f;
        ViewPane* two = f.add();
        f.area->setArrangement(ViewArea::Arrangement::Tabs);
        settle();
        FV_CHECK(f.tabs()->isVisible());
        FV_CHECK(f.tabs()->count() == 2);
        FV_CHECK(f.visibleViews() == 1);
        f.tabs()->setCurrentIndex(1);
        settle();
        FV_CHECK(f.area->current() == two);
        FV_CHECK(two->isVisible());
        two->setTitle("flat2");
        FV_CHECK(f.tabs()->tabText(1).contains("flat2"));
    });

    run("clicking a view makes it current", [] {
        Fixture f;
        ViewPane* two = f.add();
        f.area->setArrangement(ViewArea::Arrangement::Tiled);
        settle();
        QWidget* canvas = two->imageView()->canvas()->canvas();
        QMouseEvent press(QEvent::MouseButtonPress, QPointF(5, 5), canvas->mapToGlobal(QPointF(5, 5)), Qt::LeftButton,
                          Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(canvas, &press);
        FV_CHECK(f.area->current() == two);
    });

    run("detaching and attaching", [] {
        Fixture f;
        ViewPane* one = f.area->current();
        f.area->setDetached(one, true);
        FV_CHECK(!one->detached());   // the main window keeps one view
        ViewPane* two = f.add();
        f.area->setCurrent(two);
        f.area->setDetached(two, true);
        settle();
        FV_CHECK(two->detached());
        FV_CHECK(two->window() != &f.window);
        FV_CHECK(two->window()->isVisible());
        FV_CHECK(one->isVisible());   // the main window shows the attached one
        FV_CHECK(!f.tabs()->isVisible());   // no tab bar for one view
        FV_CHECK(f.area->isShown(two));
        FV_CHECK(f.area->current() == two);   // still current, still its levels
        FV_CHECK(f.levels()->currentIndex() == 1);
        FV_CHECK(f.area->neighbour(one, 1, /*attachedOnly=*/true) == one);
        // Closing its window attaches it.
        two->window()->close();
        settle();
        FV_CHECK(!two->detached());
        FV_CHECK(two->window() == &f.window);
        // Removing a detached view closes its window.
        f.area->setDetached(two, true);
        settle();
        FV_CHECK(f.area->removeView(two));
        settle();
        FV_CHECK(f.area->views().size() == 1);
    });

    run("the downsampling method changes what is drawn, not the levels", [] {
        // One bright pixel per 64×64 block, drawn at far less than 1:1.
        dip::Image image({2048, 2048}, 1, dip::DT_SFLOAT);
        image.Fill(0.0);
        auto* px = static_cast<float*>(image.Origin());
        for (dip::uint y = 33; y < 2048; y += 64)
            for (dip::uint x = 33; x < 2048; x += 64)
                px[static_cast<dip::sint>(y) * image.Stride(1) + static_cast<dip::sint>(x) * image.Stride(0)] = 1000.0f;
        ui::ImageView view;
        view.resize(700, 500);
        view.show();
        view.setDocument(std::make_shared<ImageDocument>(std::move(image)));
        view.setLevels({0.0, 1000.0});
        FV_CHECK(view.downsampling() == "mean");
        const auto brightest = [&view] {
            // Tiles come from worker threads: draw until none is missing.
            for (int i = 0; i < 100; ++i) {
                settle();
                QThread::msleep(10);
            }
            const QImage shown = view.canvas()->canvas()->grab().toImage();
            int best = 0;
            for (int y = 20; y < shown.height() - 20; ++y)
                for (int x = 20; x < shown.width() - 20; ++x) best = std::max(best, qGray(shown.pixel(x, y)));
            return best;
        };
        const int mean = brightest();
        view.setDownsampling("max");
        const int max = brightest();
        FV_CHECK(view.downsampling() == "max");
        FV_CHECK(mean < 128 && max > 250);
        FV_CHECK(view.displaySettings().levels.low == 0.0 && view.displaySettings().levels.high == 1000.0);
        view.setDownsampling("median");
        FV_CHECK(brightest() < 10);
        view.setDownsampling("nope");   // ignored
        FV_CHECK(view.downsampling() == "median");
        view.setDownsampling("mean");
        FV_CHECK(brightest() == mean);
    });

    return fv::test::report();
}
