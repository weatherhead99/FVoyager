// The loading ring (fv::ui::LoadingRing) over an ImageView's canvas: when it
// comes and goes, where it is, and how it counts a mosaic's images. Offscreen.

#include "testing.h"
#include "fv/core/Frame.h"
#include "fv/core/ImageDocument.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/ImageView.h"
#include "fv/ui/LoadingRing.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QImage>

#include <cmath>

using namespace fv;
using ui::ImageView;
using ui::LoadingRing;

namespace {

void wait(int ms) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) QApplication::processEvents(QEventLoop::AllEvents, 5);
}

std::shared_ptr<ImageDocument> document() {
    dip::Image img({64, 64}, 1, dip::DT_SFLOAT);
    img.Fill(3);
    return std::make_shared<ImageDocument>(img);
}

/// `count` images side by side, the first `read` of them with their pixels.
Frame mosaic(int count, int read) {
    Frame frame;
    for (int i = 0; i < count; ++i) {
        Layer l;
        l.name = "ccd" + std::to_string(i);
        l.toFrame.tx = 64.0 * i;
        if (i < read) l.document = document();
        else l.remote = std::make_shared<PendingPixels>(64, 64, 1, Metadata{}, l.name);
        frame.layers().push_back(std::move(l));
    }
    return frame;
}

struct Fixture {
    ImageView view;
    LoadingRing* ring = nullptr;
    Fixture() {
        view.resize(900, 600);
        view.show();
        ring = view.findChild<LoadingRing*>();
        wait(20);
    }
};

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);

    fv::test::run("comes after a while, and goes", [] {
        Fixture f;
        FV_CHECK(f.ring && !f.ring->isVisible());
        f.view.setReading(ImageView::Reading::ForThisView);
        wait(50);
        FV_CHECK(!f.ring->isVisible());   // not for a quick load
        wait(LoadingRing::kDelay + 100);
        FV_CHECK(f.ring->isVisible());
        FV_CHECK(!f.ring->inCorner());   // nothing else to see
        FV_CHECK(f.ring->total() == 0);
        const QRect canvas = f.ring->parentWidget()->rect();
        FV_CHECK(std::abs(f.ring->geometry().center().x() - canvas.center().x()) <= 1);
        FV_CHECK(std::abs(f.ring->geometry().center().y() - canvas.center().y()) <= 1);
        FV_CHECK(f.ring->testAttribute(Qt::WA_TransparentForMouseEvents));
        const QImage a = f.ring->grab().toImage();
        wait(150);
        FV_CHECK(f.ring->grab().toImage() != a);   // it turns
        f.view.setReading(ImageView::Reading::Nothing);
        FV_CHECK(!f.ring->isVisible());
    });

    fv::test::run("a mosaic: counts its images", [] {
        Fixture f;
        f.view.setReading(ImageView::Reading::ForThisView);
        wait(LoadingRing::kDelay + 100);
        f.view.setFrame(mosaic(6, 0));
        f.view.setReading(ImageView::Reading::Something);
        FV_CHECK(f.ring->isVisible());   // no new wait
        FV_CHECK(!f.ring->inCorner());
        FV_CHECK(f.ring->done() == 0 && f.ring->total() == 6);
        f.view.updateFrame(mosaic(6, 4), false);
        FV_CHECK(f.ring->done() == 4 && f.ring->total() == 6);
        f.view.updateFrame(mosaic(6, 6), false);
        FV_CHECK(!f.ring->isVisible());   // the last one is there
    });

    fv::test::run("given up part way", [] {
        Fixture f;
        f.view.setFrame(mosaic(3, 1));
        f.view.setReading(ImageView::Reading::Something);
        wait(LoadingRing::kDelay + 100);
        FV_CHECK(f.ring->isVisible());
        f.view.setReading(ImageView::Reading::Nothing);
        wait(50);
        FV_CHECK(!f.ring->isVisible());
    });

    fv::test::run("over an image: in the corner, or not at all", [] {
        Fixture f;
        f.view.setFrame(mosaic(1, 1));
        f.view.setReading(ImageView::Reading::Something);   // for another view
        wait(LoadingRing::kDelay + 100);
        FV_CHECK(!f.ring->isVisible());
        f.view.setReading(ImageView::Reading::ForThisView);
        FV_CHECK(f.ring->isVisible());
        FV_CHECK(f.ring->inCorner());
        f.view.resize(1200, 700);   // stays in the corner
        wait(50);
        const QRect canvas = f.ring->parentWidget()->rect();
        FV_CHECK(canvas.right() - f.ring->geometry().right() < 20 && f.ring->y() < 20);
    });

    return fv::test::report();
}
