#include "fv/ui/ImageView.h"

#include "fv/core/Display.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/HistogramLUTWidget.h"

#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>

namespace fv::ui {

namespace {
constexpr std::size_t kHistogramBins = 256;
constexpr std::size_t kStretchedBins = 128;
constexpr std::size_t kStretchedSamples = 250'000;   // recomputed while levels are dragged
} // namespace

ImageView::ImageView(QWidget* parent) : QWidget(parent) {
    canvas_ = new CanvasView(this);
    lut_ = new HistogramLUTWidget(this);
    lut_->setColorMap(settings_.colorMap);
    lut_->setStretch(settings_.stretch);

    planeSlider_ = new QSlider(Qt::Horizontal, this);
    planeLabel_ = new QLabel(this);
    planeBar_ = new QWidget(this);
    auto* barLayout = new QHBoxLayout(planeBar_);
    barLayout->setContentsMargins(4, 0, 4, 0);
    barLayout->addWidget(new QLabel(tr("Plane"), planeBar_));
    barLayout->addWidget(planeSlider_, 1);
    barLayout->addWidget(planeLabel_);
    planeBar_->hide();

    auto* left = new QVBoxLayout;
    left->setContentsMargins(0, 0, 0, 0);
    left->addWidget(canvas_, 1);
    left->addWidget(planeBar_);

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addLayout(left, 1);
    layout->addWidget(lut_);

    connect(lut_, &HistogramLUTWidget::levelsChanged, this, [this](fv::Levels levels) {
        settings_.levels = levels;
        scheduleRender();
    });
    connect(lut_, &HistogramLUTWidget::colorMapChanged, this, [this](const fv::ColorMap& map) {
        settings_.colorMap = map;
        scheduleRender();
    });
    connect(lut_, &HistogramLUTWidget::stretchChanged, this, [this](fv::Stretch stretch) {
        settings_.stretch = stretch;
        scheduleRender();
    });
    connect(lut_, &HistogramLUTWidget::autoLevelsRequested, this, [this](fv::AutoLevelMode mode) {
        if (!document_) return;
        settings_.levels = fv::autoLevels(view_, mode);
        lut_->setLevels(settings_.levels);
        scheduleRender();
    });
    connect(lut_, &HistogramLUTWidget::stretchedHistogramToggled, this, [this](bool visible) {
        if (visible) updateStretchedHistogram();   // skipped while hidden, so may be stale
    });
    connect(planeSlider_, &QSlider::valueChanged, this,
            [this](int value) { setPlane(static_cast<std::size_t>(value)); });
    connect(canvas_, &CanvasView::cursorMoved, this, &ImageView::describePixel);
    connect(canvas_, &CanvasView::cursorLeft, this, [this] { emit pixelInfoChanged(QString()); });
}

void ImageView::setDocument(std::shared_ptr<fv::ImageDocument> document, bool resetView) {
    document_ = std::move(document);
    plane_ = 0;
    if (!document_) {
        view_ = {};
        lut_->clearHistogram();
        stretchedDirty_ = true;
        canvas_->clearImage();
        planeBar_->hide();
        return;
    }

    const std::size_t planes = document_->planeCount();
    {
        const QSignalBlocker blocker(planeSlider_);
        planeSlider_->setRange(0, static_cast<int>(planes) - 1);
        planeSlider_->setValue(0);
    }
    planeBar_->setVisible(planes > 1);
    showPlane(resetView, /*resetLevels=*/true);
}

void ImageView::setPlane(std::size_t plane) {
    if (!document_ || plane >= document_->planeCount() || plane == plane_) return;
    plane_ = plane;
    {
        const QSignalBlocker blocker(planeSlider_);
        planeSlider_->setValue(static_cast<int>(plane));
    }
    showPlane(/*resetView=*/false, /*resetLevels=*/false);   // keep levels for comparison
}

void ImageView::showPlane(bool resetView, bool resetLevels) {
    view_ = fv::planeView(*document_, plane_);
    planeLabel_->setText(tr("%1 / %2").arg(plane_ + 1).arg(document_->planeCount()));
    if (resetLevels) {
        settings_.levels = fv::autoLevels(view_, fv::AutoLevelMode::Percentile);
        lut_->setLevels(settings_.levels);
    }
    updateHistogram();
    stretchedDirty_ = true;
    render(resetView);
}

void ImageView::updateHistogram() {
    const fv::PlaneStats stats = fv::planeStats(view_);
    if (stats.validCount == 0) {
        lut_->clearHistogram();
        return;
    }
    lut_->setHistogram(fv::computeHistogram(view_, stats.min, stats.max, kHistogramBins));
}

void ImageView::updateStretchedHistogram() {
    if (!view_.valid() || !lut_->stretchedHistogramVisible()) return;   // dirty state is kept for later
    if (!stretchedDirty_ && settings_.levels == stretchedLevels_ && settings_.stretch == stretchedStretch_) return;
    stretchedDirty_ = false;
    stretchedLevels_ = settings_.levels;
    stretchedStretch_ = settings_.stretch;
    lut_->setStretchedHistogram(fv::computeStretchedHistogram(view_, settings_.levels, settings_.stretch,
                                                              kStretchedBins, kStretchedSamples));
}

void ImageView::scheduleRender() {
    // Coalesce bursts (level dragging) into one render per event-loop pass.
    if (renderQueued_) return;
    renderQueued_ = true;
    QTimer::singleShot(0, this, [this] {
        renderQueued_ = false;
        render(/*resetView=*/false);
    });
}

void ImageView::render(bool resetView) {
    if (!view_.valid()) return;
    QImage image(static_cast<int>(view_.width), static_cast<int>(view_.height), QImage::Format_ARGB32);
    fv::renderPlane(view_, settings_, reinterpret_cast<std::uint32_t*>(image.bits()),
                    static_cast<std::size_t>(image.bytesPerLine() / 4), /*flipY=*/true);
    canvas_->setImage(image, resetView);
    updateStretchedHistogram();   // no-op for colour-map-only changes
}

void ImageView::describePixel(QPointF position) {
    if (!view_.valid()) return;
    const double fx = std::round(position.x());
    const double fy = std::round(position.y());
    if (fx < 0 || fy < 0 || fx >= static_cast<double>(view_.width) || fy >= static_cast<double>(view_.height)) {
        emit pixelInfoChanged(QString());
        return;
    }
    const auto x = static_cast<std::size_t>(fx);
    const auto y = static_cast<std::size_t>(fy);
    const auto value = fv::sampleAt(view_, x, y);
    const QString valueText = value ? QString::number(*value, 'g', 7) : tr("no data");
    // 0-based array indices, plus the 1-based FITS pixel convention.
    emit pixelInfoChanged(tr("x %1  y %2  (FITS %3, %4)   value %5")
                              .arg(x)
                              .arg(y)
                              .arg(x + 1)
                              .arg(y + 1)
                              .arg(valueText));
}

} // namespace fv::ui
