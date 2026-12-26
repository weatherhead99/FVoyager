#include "fv/ui/ImageView.h"

#include "fv/core/Analysis.h"

#include "fv/ui/ImageLayerItem.h"

#include "fv/core/Display.h"
#include "fv/ui/CanvasView.h"
#include "fv/ui/HistogramLUTWidget.h"
#include "fv/ui/LoadingRing.h"

#include <QHBoxLayout>
#include <QImage>
#include <QApplication>
#include <QLabel>
#include <QMetaObject>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fv::ui {

namespace {

constexpr std::size_t kHistogramBins = 256;
constexpr std::size_t kStretchedBins = 128;
constexpr std::size_t kStretchedSamples = 250'000;   // while levels are dragged; 0 = every pixel
// The sidebar histograms read a decimated pyramid level (a regular sample)
// of about this many pixels; smaller images are read whole.
constexpr std::size_t kHistogramSamples = 4'000'000;

QTransform toQTransform(const fv::Affine2D& t) {
    // QTransform: x' = m11 x + m21 y + dx,  y' = m12 x + m22 y + dy.
    return QTransform(t.a, t.c, t.b, t.d, t.tx, t.ty);
}

QRectF toQRectF(const fv::Bounds& b) {
    return b.valid ? QRectF(QPointF(b.xMin, b.yMin), QPointF(b.xMax, b.yMax)) : QRectF();
}

QList<ImageView*>& instances() {
    static QList<ImageView*> list;
    return list;
}

CanvasBackground& currentBackground() {
    static CanvasBackground background;   // set by the application (fvoyager.toml)
    return background;
}

} // namespace

CanvasBackground ImageView::canvasBackground() { return currentBackground(); }

namespace {
bool usePyramid = true;
} // namespace

bool ImageView::pyramidEnabled() { return usePyramid; }

void ImageView::setPyramidEnabled(bool enabled) {
    if (enabled == usePyramid) return;
    usePyramid = enabled;
    ImageLayerItem::setUsePyramid(enabled);
    for (ImageView* v : instances()) {
        if (v->frame_.empty()) continue;
        v->updateHistogram();
        v->stretchedDirty_ = true;
        v->updateStretchedHistogram();
        v->canvas_->replot();
    }
}

void ImageView::setCanvasBackground(const CanvasBackground& background) {
    if (background == currentBackground()) return;
    currentBackground() = background;
    for (ImageView* v : instances()) v->applyBackground();
}

void ImageView::applyBackground() {
    const CanvasBackground& b = currentBackground();
    QColor colour = b.color;
    if (b.mode == CanvasBackground::Mode::ColorMapLow) {
        const fv::Rgba c = fv::displayColorAt(settings_, 0.0);   // the lowest values' colour
        colour = QColor(c.r, c.g, c.b);
    }
    if (canvas_->canvasBackground().color() == colour) return;
    canvas_->setCanvasBackground(colour);
    canvas_->replot();
}

ImageView::~ImageView() {
    *alive_ = false;
    instances().removeAll(this);
    if (lutTaken_) delete lut_.data();   // placed elsewhere, still ours
}

QWidget* ImageView::takeLevelsPanel() {
    if (lutTaken_ || !lut_) return nullptr;
    layout()->removeWidget(lut_);
    lut_->setParent(nullptr);
    lutTaken_ = true;
    return lut_;
}

ImageView::ImageView(QWidget* parent) : QWidget(parent) {
    canvas_ = new CanvasView(this);
    lut_ = new HistogramLUTWidget(this);
    lut_->setColorMap(settings_.colorMap);
    lut_->setStretch(settings_.stretch);
    loadingRing_ = new LoadingRing(canvas_->canvas());
    instances().append(this);
    applyBackground();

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
        autoLevelsPending_ = false;   // the user's levels win over late overviews
        if (perLayerLevels_) {   // dragging the shared levels takes over
            perLayerLevels_ = false;
            stretchedDirty_ = true;
            emit perLayerLevelsChanged(false);
        }
        scheduleRender();
    });
    // Replace the sampled histogram shown during the drag with an exact one.
    connect(lut_, &HistogramLUTWidget::levelsDragFinished, this, [this] { updateStretchedHistogram(); });
    connect(lut_, &HistogramLUTWidget::colorMapChanged, this, [this](const fv::ColorMap& map) {
        settings_.colorMap = map;
        applyBackground();
        scheduleRender();
    });
    connect(lut_, &HistogramLUTWidget::stretchChanged, this, [this](fv::Stretch stretch) {
        settings_.stretch = stretch;
        scheduleRender();
    });
    connect(lut_, &HistogramLUTWidget::autoLevelsRequested, this, [this](const fv::AutoLevels& method) {
        if (frame_.empty()) return;
        computeAutoLevels(method);
        scheduleRender();
    });
    connect(lut_, &HistogramLUTWidget::viewRangeChanged, this, &ImageView::updateDetailHistogram);
    connect(lut_, &HistogramLUTWidget::boxLevelsRequested, canvas_, &CanvasView::setBoxLevelsTool);
    connect(canvas_, &CanvasView::boxLevelsToolChanged, lut_, &HistogramLUTWidget::setBoxLevelsChecked);
    connect(canvas_, &CanvasView::boxPicked, this, [this](QRectF rect) {
        fv::Region box;
        box.shape = fv::RegionShape::Rectangle;
        box.xMin = rect.left();
        box.xMax = rect.right();
        box.yMin = rect.top();
        box.yMax = rect.bottom();
        bool coarse = false;
        const bool applied = applyAutoLevelsInside(box, HistogramLUTWidget::autoMethod(), &coarse);
        emit boxLevelsApplied(applied, coarse);
    });
    connect(lut_, &HistogramLUTWidget::stretchedHistogramToggled, this, [this](bool visible) {
        if (visible) updateStretchedHistogram();   // skipped while hidden, so may be stale
    });
    connect(planeSlider_, &QSlider::valueChanged, this,
            [this](int value) { setPlane(static_cast<std::size_t>(value)); });
    connect(lut_, &HistogramLUTWidget::contrastBiasResetRequested, this, &ImageView::resetContrastBias);
    connect(lut_, &HistogramLUTWidget::contrastBiasChanged, this, &ImageView::setContrastBias);
    connect(canvas_, &CanvasView::colorDragStarted, this, &ImageView::startColorDrag);
    connect(canvas_, &CanvasView::colorDragged, this, &ImageView::moveColorDrag);
    connect(canvas_, &CanvasView::colorDragFinished, this, [this] { endColorDrag(false); });
    connect(canvas_, &CanvasView::colorDragCancelled, this, [this] { endColorDrag(true); });
    connect(canvas_, &CanvasView::colorResetRequested, this, &ImageView::resetColorDrag);
    connect(canvas_, &CanvasView::cursorMoved, this, &ImageView::describePixel);
    connect(canvas_, &CanvasView::cursorLeft, this, [this] { emit pixelInfoChanged(QString()); });
    connect(canvas_, &CanvasView::clicked, this, [this](QPointF position) {
        if (const auto hit = frame_.hitTest(position.x(), position.y())) emit layerClicked(hit->layer);
    });
}

void ImageView::setDocument(std::shared_ptr<fv::ImageDocument> document, bool resetView) {
    if (!document) {
        setFrame(fv::Frame{}, resetView);
        return;
    }
    setFrame(fv::Frame::single(std::move(document)), resetView);
}

std::shared_ptr<fv::ImageDocument> ImageView::document() const {
    return frame_.layers().size() == 1 ? frame_.layers().front().document : nullptr;
}

std::string ImageView::turnKey(const fv::Layer& layer, std::size_t index) {
    return fv::turnKey(layer, index);
}

void ImageView::applyTurns(fv::Frame& frame, bool update) {
    std::vector<fv::Affine2D> given;
    for (std::size_t i = 0; i < frame.layers().size(); ++i) {
        fv::Layer& layer = frame.layers()[i];
        // Handed back as shown (e.g. trims changing only crops): already turned.
        if (update && i < frame_.layers().size() && i < givenToFrame_.size() && frame_.layers()[i].name == layer.name &&
            frame_.layers()[i].toFrame == layer.toFrame) {
            given.push_back(givenToFrame_[i]);
            continue;
        }
        given.push_back(layer.toFrame);
        if (const auto it = turns_.find(turnKey(layer, i)); it != turns_.end()) fv::orientLayer(layer, it->second);
    }
    givenToFrame_ = std::move(given);
}

void ImageView::orientLayers(const std::vector<std::size_t>& layers, fv::Orientation step) {
    const fv::Affine2D m = fv::orientationStep(step);
    bool changed = false;
    for (std::size_t i : layers) {
        if (i >= frame_.layers().size()) continue;
        fv::Layer& layer = frame_.layers()[i];
        const std::string key = turnKey(layer, i);
        const auto it = turns_.find(key);
        const fv::Affine2D total = m * (it != turns_.end() ? it->second : fv::Affine2D{});
        if (total == fv::Affine2D{}) turns_.erase(key);
        else turns_[key] = total;
        fv::orientLayer(layer, m);
        changed = true;
    }
    if (!changed) return;
    updateWorld();
    render(/*resetView=*/false);
    emit dataChanged();
}

void ImageView::setTurns(std::map<std::string, fv::Affine2D> turns) {
    std::erase_if(turns, [](const auto& entry) { return entry.second == fv::Affine2D{}; });
    turns_ = std::move(turns);
    bool changed = false;
    for (std::size_t i = 0; i < frame_.layers().size() && i < givenToFrame_.size(); ++i) {
        fv::Layer& layer = frame_.layers()[i];
        const fv::Affine2D before = layer.toFrame;
        layer.toFrame = givenToFrame_[i];
        if (const auto it = turns_.find(turnKey(layer, i)); it != turns_.end()) fv::orientLayer(layer, it->second);
        changed = changed || layer.toFrame != before;
    }
    if (!changed) return;
    updateWorld();
    render(/*resetView=*/false);
    emit dataChanged();
}

void ImageView::forgetOrientation() {
    turns_.clear();
}

void ImageView::resetOrientation(const std::vector<std::size_t>& layers) {
    bool changed = false;
    for (std::size_t i : layers) {
        if (i >= frame_.layers().size() || i >= givenToFrame_.size()) continue;
        turns_.erase(turnKey(frame_.layers()[i], i));
        if (frame_.layers()[i].toFrame == givenToFrame_[i]) continue;
        frame_.layers()[i].toFrame = givenToFrame_[i];
        changed = true;
    }
    if (!changed) return;
    updateWorld();
    render(/*resetView=*/false);
    emit dataChanged();
}

fv::Affine2D ImageView::layerTurn(std::size_t layer) const {
    if (layer >= frame_.layers().size() || layer >= givenToFrame_.size()) return {};
    return frame_.layers()[layer].toFrame * givenToFrame_[layer].inverse();
}

void ImageView::setReading(Reading reading) {
    if (reading == reading_) return;
    // The ring stands where "No image loaded" would, which is no longer so.
    if ((reading == Reading::ForThisView) != (reading_ == Reading::ForThisView))
        canvas_->setPlaceholderText(reading == Reading::ForThisView ? QStringLiteral(" ") : QString());
    reading_ = reading;
    updateLoadingRing();
}

void ImageView::updateLoadingRing() {
    const auto& layers = frame_.layers();
    const auto pending = std::count_if(layers.begin(), layers.end(), [](const fv::Layer& l) { return l.pending(); });
    // Of a read given up part way, layers stay pending: none is awaited then.
    awaited_ = reading_ == Reading::Nothing ? 0 : static_cast<int>(pending);
    const int total = static_cast<int>(layers.size());
    loadingRing_->setProgress(awaited_ ? total - awaited_ : 0, awaited_ ? total : 0);
    loadingRing_->setInCorner(!awaited_ && !frame_.empty());
    loadingRing_->setWanted(awaited_ > 0 || reading_ == Reading::ForThisView);
    loadingRing_->setReading(reading_ != Reading::Nothing);
    if (awaited_ == 0 && histogramSampled_ && !frame_.empty()) {   // the coarse ones made meanwhile
        updateHistogram();
        updateStretchedHistogram();
    }
}

void ImageView::setFrame(fv::Frame frame, bool resetView) {
    applyTurns(frame, /*update=*/false);
    frame_ = std::move(frame);
    histogramSampled_ = false;   // made anew below
    updateLoadingRing();
    updateWorld();
    plane_ = 0;
    views_.clear();
    pyramids_.clear();
    layerLevels_.clear();
    stretchedDirty_ = true;
    if (frame_.empty()) {
        lut_->clearHistogram();
        canvas_->clearImage();
        planeBar_->hide();
        emit dataChanged();
        return;
    }

    const std::size_t planes = frame_.planeCount();
    {
        const QSignalBlocker blocker(planeSlider_);
        planeSlider_->setRange(0, static_cast<int>(planes) - 1);
        planeSlider_->setValue(0);
    }
    planeBar_->setVisible(planes > 1);
    showPlane(resetView, /*resetLevels=*/true);
}

void ImageView::updateFrame(fv::Frame frame, bool resetLevels) {
    if (frame_.empty() || frame.empty()) {
        setFrame(std::move(frame), /*resetView=*/true);
        return;
    }
    applyTurns(frame, /*update=*/true);
    frame_ = std::move(frame);
    histogramSampled_ = false;   // made anew below
    updateLoadingRing();
    updateWorld();
    const std::size_t planes = frame_.planeCount();
    if (plane_ >= planes) plane_ = 0;
    {
        const QSignalBlocker blocker(planeSlider_);
        planeSlider_->setRange(0, static_cast<int>(planes) - 1);
        planeSlider_->setValue(static_cast<int>(plane_));
    }
    planeBar_->setVisible(planes > 1);
    stretchedDirty_ = true;
    // Auto levels made before all the pixels were there (a mosaic filling
    // in as it is read, remote overviews): made again with what is there now.
    const bool redoAuto = autoLevelsPending_ && !resetLevels;
    showPlane(/*resetView=*/false, resetLevels);
    if (redoAuto && autoLevelsPending_) {
        computeAutoLevels(pendingAuto_);
        updateHistogram();   // its clipped fractions, for the new levels
        scheduleRender();
    }
}

void ImageView::setLevels(fv::Levels levels) {
    settings_.levels = levels;
    autoLevelsPending_ = false;
    lut_->setLevels(levels);
    layerLevels_.assign(views_.size(), levels);
    if (perLayerLevels_) {
        perLayerLevels_ = false;
        emit perLayerLevelsChanged(false);
    }
    stretchedDirty_ = true;
    scheduleRender();
}

void ImageView::applyAutoLevels(fv::AutoLevelMode mode) {
    fv::AutoLevels method = HistogramLUTWidget::autoMethod();   // its parameters
    method.mode = mode;
    applyAutoLevels(method);
}

bool ImageView::applyAutoLevelsInside(const fv::Region& rect, const fv::AutoLevels& method, bool* coarse) {
    if (coarse) *coarse = false;
    if (frame_.empty()) return false;
    const std::vector<fv::PlaneView> inside = fv::viewsInside(frame_, views_, rect, coarse);
    std::vector<fv::PlaneView> covered;
    for (const fv::PlaneView& v : inside)
        if (v.valid()) covered.push_back(v);
    if (covered.empty() || fv::planeStats(covered).validCount == 0) return false;
    autoLevelsPending_ = false;   // late overviews must not undo them
    if (perLayerLevels_) {
        if (layerLevels_.size() != views_.size()) layerLevels_.assign(views_.size(), settings_.levels);
        for (std::size_t i = 0; i < inside.size() && i < layerLevels_.size(); ++i)
            if (inside[i].valid() && fv::planeStats(inside[i]).validCount > 0)
                layerLevels_[i] = fv::autoLevels(inside[i], method);
    } else {
        settings_.levels = fv::autoLevels(covered, method);
        lut_->setLevels(settings_.levels);
        layerLevels_.assign(views_.size(), settings_.levels);
    }
    stretchedDirty_ = true;
    scheduleRender();
    return true;
}

void ImageView::applyAutoLevels(const fv::AutoLevels& method) {
    if (frame_.empty()) return;
    computeAutoLevels(method);
    scheduleRender();
}

void ImageView::setStretch(fv::Stretch stretch) {
    settings_.stretch = stretch;
    lut_->setStretch(stretch);
    scheduleRender();
}

void ImageView::setColorMap(const fv::ColorMap& map) {
    settings_.colorMap = map;
    lut_->setColorMap(map);
    applyBackground();
    scheduleRender();
}

namespace {
constexpr double kMinColorContrast = 0.05;
constexpr double kMaxColorContrast = 50.0;
QString levelText(double v) { return QString::number(v, 'g', 6); }
} // namespace

void ImageView::setContrastBias(double contrast, double bias) {
    if (!std::isfinite(contrast) || !(contrast > 0.0)) contrast = fv::kDefaultColorContrast;
    if (!std::isfinite(bias)) bias = fv::kDefaultColorBias;
    contrast = std::clamp(contrast, kMinColorContrast, kMaxColorContrast);
    if (contrast == settings_.colorContrast && bias == settings_.colorBias) return;
    settings_.colorContrast = contrast;
    settings_.colorBias = bias;
    lut_->setContrastBias(contrast, bias);
    applyBackground();
    scheduleRender();
}

void ImageView::resetContrastBias() {
    setContrastBias(fv::kDefaultColorContrast, fv::kDefaultColorBias);
}

void ImageView::startColorDrag(QPointF frame) {
    if (frame_.empty()) return;
    ColorDrag drag;
    drag.levels = canvas_->navigationMode() == NavigationMode::RightDragLevels;
    drag.shared = settings_.levels;
    drag.layers = layerLevels_;
    drag.contrast = settings_.colorContrast;
    drag.bias = settings_.colorBias;
    if (drag.levels && perLayerLevels_)
        if (const auto hit = frame_.hitTest(frame.x(), frame.y())) drag.layer = hit->layer;
    colorDrag_ = std::move(drag);
}

void ImageView::moveColorDrag(double bias, double contrast) {
    if (!colorDrag_) return;
    const ColorDrag& d = *colorDrag_;
    if (!d.levels) {
        setContrastBias(d.contrast * contrast, d.bias + bias);
        emit colorDragInfo(tr("Contrast %1, bias %2")
                               .arg(settings_.colorContrast, 0, 'f', 2)
                               .arg(settings_.colorBias, 0, 'f', 3));
        return;
    }
    // Window/level: the same gesture from contrast 1 and bias 0.5, turned
    // into levels through the stretch (fv::contrastBiasLevels).
    const double c = std::clamp(contrast, kMinColorContrast, kMaxColorContrast);
    const double b = fv::kDefaultColorBias + bias;
    autoLevelsPending_ = false;   // the user's levels win over late overviews
    fv::Levels shown;
    if (!perLayerLevels_) {
        shown = fv::contrastBiasLevels(d.shared, settings_.stretch, c, b);
        settings_.levels = shown;
        lut_->setLevels(shown);
        layerLevels_.assign(views_.size(), shown);
    } else {
        for (std::size_t i = 0; i < layerLevels_.size() && i < d.layers.size(); ++i)
            if (!d.layer || *d.layer == i) layerLevels_[i] = fv::contrastBiasLevels(d.layers[i], settings_.stretch, c, b);
        shown = d.layer && *d.layer < layerLevels_.size() ? layerLevels_[*d.layer] : fv::Levels{};
        stretchedDirty_ = true;
    }
    scheduleRender();
    if (perLayerLevels_ && !d.layer)
        emit colorDragInfo(tr("Every layer's levels: contrast %1, bias %2").arg(c, 0, 'f', 2).arg(b, 0, 'f', 3));
    else
        emit colorDragInfo(tr("%1low %2, high %3 (level %4, window %5)")
                               .arg(d.layer && *d.layer < frame_.layers().size()
                                        ? tr("Layer %1: ").arg(QString::fromStdString(frame_.layers()[*d.layer].name))
                                        : QString(),
                                    levelText(shown.low), levelText(shown.high), levelText(0.5 * (shown.low + shown.high)),
                                    levelText(shown.high - shown.low)));
}

void ImageView::endColorDrag(bool cancelled) {
    if (!colorDrag_) return;
    const ColorDrag d = std::move(*colorDrag_);
    colorDrag_.reset();
    if (cancelled) {   // as at the press
        if (d.levels) {
            settings_.levels = d.shared;
            lut_->setLevels(d.shared);
            if (d.layers.size() == layerLevels_.size()) layerLevels_ = d.layers;
            stretchedDirty_ = true;
            scheduleRender();
        } else {
            setContrastBias(d.contrast, d.bias);
        }
    }
    // Replace the sampled stretched histogram shown during the drag with an exact one.
    if (d.levels && !renderQueued_) updateStretchedHistogram();
    emit colorDragInfo(QString());
}

void ImageView::resetColorDrag() {
    if (colorDrag_) return;
    if (canvas_->navigationMode() == NavigationMode::RightDragLevels) {
        if (frame_.empty()) return;
        applyAutoLevels(HistogramLUTWidget::autoMethod());
    } else {
        resetContrastBias();
    }
}

void ImageView::setLayerVisible(std::size_t layer, bool visible) {
    if (layer >= frame_.layers().size() || frame_.layers()[layer].visible == visible) return;
    frame_.layers()[layer].visible = visible;
    updateHistogram();   // statistics cover the visible layers; levels are kept
    stretchedDirty_ = true;
    render(/*resetView=*/false);
    emit dataChanged();
}

void ImageView::setLayersVisible(const std::vector<bool>& visible, bool fit) {
    bool changed = false;
    auto& layers = frame_.layers();
    for (std::size_t i = 0; i < layers.size() && i < visible.size(); ++i) {
        if (layers[i].visible == visible[i]) continue;
        layers[i].visible = visible[i];
        changed = true;
    }
    if (!changed && !fit) return;
    if (changed) {
        updateHistogram();
        stretchedDirty_ = true;
    }
    render(/*resetView=*/fit);
    if (changed) emit dataChanged();
}

void ImageView::setPerLayerLevels(bool enabled) {
    if (enabled == perLayerLevels_) return;
    perLayerLevels_ = enabled;
    if (enabled) computeAutoLevels(HistogramLUTWidget::autoMethod());
    stretchedDirty_ = true;
    scheduleRender();
}

void ImageView::setPlane(std::size_t plane) {
    if (frame_.empty() || plane >= frame_.planeCount() || plane == plane_) return;
    plane_ = plane;
    {
        const QSignalBlocker blocker(planeSlider_);
        planeSlider_->setValue(static_cast<int>(plane));
    }
    showPlane(/*resetView=*/false, /*resetLevels=*/false);   // keep levels for comparison
}

void ImageView::showPlane(bool resetView, bool resetLevels) {
    // Remote layers keep their tile sources (and so their fetched tiles)
    // while their pixels and plane stay the same, e.g. across trims.
    std::vector<LayerPyramid> oldPyramids = std::move(pyramids_);
    std::vector<Overview> oldOverviews = std::move(overviews_);
    views_.clear();
    pyramids_.clear();
    overviews_.clear();
    for (const fv::Layer& layer : frame_.layers()) {
        views_.push_back(layer.document ? fv::planeView(*layer.document, plane_) : fv::PlaneView{});
        LayerPyramid lp;
        Overview ov;
        if (layer.document) {
            for (LayerPyramid& old : oldPyramids)
                if (old.source && old.document == layer.document && old.version == layer.document->version() &&
                    old.plane == plane_) {
                    lp = std::move(old);
                    break;
                }
        } else if (layer.remote) {
            for (LayerPyramid& old : oldPyramids)
                if (old.source && old.remote == layer.remote && old.plane == plane_) {
                    lp = std::move(old);
                    break;
                }
            for (Overview& old : oldOverviews)
                if (old.source && old.remote == layer.remote && old.plane == plane_) {
                    ov = std::move(old);
                    break;
                }
        }
        pyramids_.push_back(std::move(lp));
        overviews_.push_back(std::move(ov));
    }
    requestOverviews();
    planeLabel_->setText(tr("%1 / %2").arg(plane_ + 1).arg(frame_.planeCount()));
    if (resetLevels || layerLevels_.size() != views_.size()) computeAutoLevels(HistogramLUTWidget::autoMethod());
    updateHistogram();
    stretchedDirty_ = true;
    render(resetView);
    emit dataChanged();
}

void ImageView::computeAutoLevels(const fv::AutoLevels& method) {
    // Shared levels from all visible layers together; per-layer ones from each.
    settings_.levels = fv::autoLevels(visibleViews(), method);
    lut_->setLevels(settings_.levels);
    layerLevels_.assign(views_.size(), settings_.levels);
    if (perLayerLevels_) {
        for (std::size_t i = 0; i < views_.size(); ++i)
            if (views_[i].valid()) layerLevels_[i] = fv::autoLevels(views_[i], method);
    }
    stretchedDirty_ = true;
    // Remote layers whose overview has not arrived: redo these levels then.
    autoLevelsPending_ = false;
    pendingAuto_ = method;
    for (std::size_t i = 0; i < views_.size() && i < overviews_.size(); ++i)
        if (overviews_[i].source && frame_.layers()[i].visible && !views_[i].valid()) autoLevelsPending_ = true;
}

void ImageView::requestOverviews() {
    for (std::size_t i = 0; i < frame_.layers().size() && i < overviews_.size(); ++i) {
        const fv::Layer& layer = frame_.layers()[i];
        if (layer.document || !layer.remote) continue;
        Overview& o = overviews_[i];
        if (!o.source) o = {layer.remote->tiles(plane_), nullptr, layer.remote, plane_};
        // The coarsest level fits in one tile.
        const fv::TileIndex top{o.source->levelCount() - 1, 0, 0};
        std::shared_ptr<const void> keep;
        const fv::PlaneView v = o.source->readyTile(top, keep);
        if (v.valid()) {
            views_[i] = v;
            o.keep = std::move(keep);
            continue;
        }
        o.source->request({top}, [alive = alive_, this] {
            // On a fetcher thread: hand over to the GUI thread.
            QMetaObject::invokeMethod(
                qApp, [alive, this] { if (*alive) overviewArrived(); }, Qt::QueuedConnection);
        });
    }
}

void ImageView::overviewArrived() {
    bool changed = false;
    for (std::size_t i = 0; i < overviews_.size() && i < views_.size(); ++i) {
        Overview& o = overviews_[i];
        if (!o.source || views_[i].valid()) continue;
        std::shared_ptr<const void> keep;
        const fv::PlaneView v = o.source->readyTile({o.source->levelCount() - 1, 0, 0}, keep);
        if (!v.valid()) continue;
        views_[i] = v;
        o.keep = std::move(keep);
        changed = true;
    }
    if (!changed) return;
    if (autoLevelsPending_) computeAutoLevels(pendingAuto_);
    updateHistogram();
    stretchedDirty_ = true;
    scheduleRender();
}

std::vector<fv::PlaneView> ImageView::visibleViews() const {
    std::vector<fv::PlaneView> out;
    for (std::size_t i = 0; i < views_.size() && i < frame_.layers().size(); ++i)
        if (frame_.layers()[i].visible && views_[i].valid()) out.push_back(views_[i]);
    return out;
}

std::vector<fv::PlaneView> ImageView::histogramViews() const {
    // Few while layers are still arriving: made again for each batch, they
    // would hold up the window (and the loading ring).
    if (awaited_ > 0) return fv::sampledViews(visibleViews(), kStretchedSamples);
    return fv::sampledViews(visibleViews(), usePyramid ? kHistogramSamples : 0);   // 0: every pixel
}

void ImageView::updateHistogram() {
    histogramSampled_ = awaited_ > 0;
    const std::vector<fv::PlaneView> views = histogramViews();
    const fv::PlaneStats stats = fv::planeStats(views);
    if (stats.validCount == 0) {
        lut_->clearHistogram();
        return;
    }
    lut_->setHistogram(fv::computeHistogram(views, stats.min, stats.max, kHistogramBins));
    updateDetailHistogram();
}

void ImageView::updateDetailHistogram() {
    const auto range = lut_->zoomRange();
    if (!range) return;
    const std::vector<fv::PlaneView> views = histogramViews();
    const fv::PlaneStats stats = fv::planeStats(views);
    const double low = std::max(range->first, stats.min);
    const double high = std::min(range->second, stats.max);
    if (stats.validCount == 0 || !(high > low)) return;
    lut_->setDetailHistogram(fv::computeHistogram(views, low, high, kHistogramBins));
}

void ImageView::updateStretchedHistogram(bool sampled) {
    if (frame_.empty() || !lut_->stretchedHistogramVisible()) return;   // dirty state is kept for later
    sampled = sampled || awaited_ > 0;
    if (!stretchedDirty_ && settings_.levels == stretchedLevels_ && settings_.stretch == stretchedStretch_ &&
        (sampled || !stretchedSampled_))
        return;
    stretchedDirty_ = false;
    stretchedLevels_ = settings_.levels;
    stretchedStretch_ = settings_.stretch;
    stretchedSampled_ = sampled;

    // Sum over visible layers, each with the levels it is rendered with and
    // a share of the sample budget proportional to its size.
    std::size_t totalPixels = 0;
    for (const fv::PlaneView& v : visibleViews()) totalPixels += v.pixelCount();
    fv::StretchedHistogram sum;
    sum.counts.assign(kStretchedBins, 0);
    for (std::size_t i = 0; i < views_.size(); ++i) {
        if (!frame_.layers()[i].visible || !views_[i].valid() || totalPixels == 0) continue;
        const double share = static_cast<double>(views_[i].pixelCount()) / static_cast<double>(totalPixels);
        const std::size_t budget =
            sampled      ? std::max<std::size_t>(1, static_cast<std::size_t>(share * kStretchedSamples))
            : usePyramid ? std::max<std::size_t>(1, static_cast<std::size_t>(share * kHistogramSamples))
                         : 0;   // every pixel
        const fv::Levels levels = perLayerLevels_ ? layerLevels_[i] : settings_.levels;
        sum.add(fv::computeStretchedHistogram(views_[i], levels, settings_.stretch, kStretchedBins, budget));
    }
    lut_->setStretchedHistogram(sum);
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
    if (frame_.empty()) return;
    std::vector<CanvasLayer> layers;
    layers.reserve(views_.size());
    for (std::size_t i = 0; i < views_.size(); ++i) {
        const fv::Layer& layer = frame_.layers()[i];
        CanvasLayer out;
        const bool remote = !layer.document && layer.remote;
        out.visible = layer.visible && (remote || views_[i].valid());
        out.toFrame = toQTransform(layer.toFrame);
        const fv::PixelRect shown = layer.shownPixels();
        out.clip = toQRectF(fv::pixelEdges(shown));
        out.visible = out.visible && !shown.empty();
        if (out.visible) {
            LayerPyramid& lp = pyramids_[i];
            if (remote) {
                // The server's tiles cover its shown pixels; a local crop
                // (trims) only clips them.
                if (!lp.source) lp = {layer.remote->tiles(plane_), {}, layer.remote, plane_, nullptr, 0};
                const fv::PixelRect tiled = layer.remote->tiledPixels();
                out.origin = QPoint(static_cast<int>(tiled.x0), static_cast<int>(tiled.y0));
            } else {
                if (!lp.source || lp.shown != shown) {
                    const fv::PlaneView part = fv::cropView(
                        views_[i], static_cast<std::size_t>(shown.x0), static_cast<std::size_t>(shown.y0),
                        static_cast<std::size_t>(shown.width()), static_cast<std::size_t>(shown.height()));
                    lp = {std::make_shared<const fv::Pyramid>(part, layer.document), shown, nullptr, plane_,
                          layer.document, layer.document->version()};
                }
                out.origin = QPoint(static_cast<int>(shown.x0), static_cast<int>(shown.y0));
            }
            out.source = lp.source;
            out.settings = settings_;
            if (perLayerLevels_ && i < layerLevels_.size()) out.settings.levels = layerLevels_[i];
        }
        layers.push_back(std::move(out));
    }
    canvas_->setLayers(layers, resetView);
    // Sampled while levels are being dragged, on the panel or the canvas.
    updateStretchedHistogram(lut_->levelsDragging() || (colorDrag_ && colorDrag_->levels));   // no-op for colour-map-only changes
    emit displayChanged();
}

// --- world coordinates ----------------------------------------------------------------

namespace {

std::string worldKey(const fv::Frame& frame, const fv::WorldSettings& s) {
    std::string key;
    const auto number = [&key](double v) {
        char buffer[32];
        std::snprintf(buffer, sizeof buffer, "%.17g,", v);
        key += buffer;
    };
    const auto linear = [&](const std::optional<fv::LinearWorld>& w) {
        if (!w) {
            key += "-;";
            return;
        }
        for (double v : {w->scaleX, w->offsetX, w->scaleY, w->offsetY}) number(v);
        key += w->unit + "," + w->nameX + "," + w->nameY + ";";
    };
    linear(s.manual);
    linear(s.profile);
    key += s.useHeader ? "h" : "-";
    key += s.headerAlt;
    key += "|";
    for (const fv::WorldLayer& l : fv::worldLayers(frame)) {
        key += l.name + "@";
        char buffer[48];
        std::snprintf(buffer, sizeof buffer, "%p:%zu:", static_cast<const void*>(l.header), l.header ? l.header->size() : 0);
        key += buffer;
        for (double v : {l.toFrame.a, l.toFrame.b, l.toFrame.c, l.toFrame.d, l.toFrame.tx, l.toFrame.ty}) number(v);
        for (long long v : {l.pixels.x0, l.pixels.x1, l.pixels.y0, l.pixels.y1}) key += std::to_string(v) + ",";
        key += ";";
    }
    return key;
}

} // namespace

void ImageView::setWorldSettings(const fv::WorldSettings& settings) {
    worldSettings_ = settings;
    updateWorld();
}

void ImageView::setWorldAxes(bool on) {
    if (worldAxes_ == on) return;
    worldAxes_ = on;
    applyWorldAxes();
}

void ImageView::updateWorld() {
    std::string key = worldKey(frame_, worldSettings_);
    if (key == worldKey_) return;
    worldKey_ = std::move(key);
    const std::vector<fv::WorldLayer> layers = fv::worldLayers(frame_);
    world_ = fv::resolveWorld(layers, worldSettings_);
    applyWorldAxes();
    emit worldChanged();
}

CanvasView::ScaleBar ImageView::exportScaleBar(const QRectF& area) const {
    const QPointF c = area.center();
    if (world_.celestial()) {
        const fv::Wcs* wcs = world_.wcs();
        const auto lon = static_cast<std::size_t>(wcs->longitudeAxis());
        const auto lat = static_cast<std::size_t>(wcs->latitudeAxis());
        const auto a = world_.toWorld(c.x(), c.y(), plane_);
        const auto b = world_.toWorld(c.x() + 1.0, c.y(), plane_);
        if (a && b && lon < a->size() && lat < a->size() && lon < b->size() && lat < b->size()) {
            // Haversine: the angle between the two points, in degrees.
            constexpr double rad = 3.14159265358979323846 / 180.0;
            const double lat1 = (*a)[lat] * rad, lat2 = (*b)[lat] * rad;
            const double dLat = lat2 - lat1, dLon = ((*b)[lon] - (*a)[lon]) * rad;
            const double h = std::pow(std::sin(dLat / 2.0), 2) +
                             std::cos(lat1) * std::cos(lat2) * std::pow(std::sin(dLon / 2.0), 2);
            const double degrees = 2.0 * std::asin(std::sqrt(std::min(1.0, h))) / rad;
            if (degrees > 0.0 && std::isfinite(degrees)) return {degrees, QString(), true};
        }
    } else if (world_.axisAligned()) {
        const fv::Affine2D map = *world_.linearMap();
        const std::vector<fv::WorldAxisInfo> axes = world_.axes();
        if (!axes.empty() && !axes[0].unit.empty() && map.a != 0.0 && std::isfinite(map.a))
            return {std::abs(map.a), QString::fromStdString(axes[0].unit), false};
    }
    return {1.0, tr("px"), false};
}

void ImageView::applyWorldAxes() {
    std::optional<CanvasView::AxisWorld> x, y;
    if (worldAxes_ && world_.axisAligned()) {
        const fv::Affine2D map = *world_.linearMap();
        const std::vector<fv::WorldAxisInfo> axes = world_.axes();
        const auto title = [&axes](std::size_t i) {
            const fv::WorldAxisInfo& a = axes[i];
            return a.unit.empty() ? QString::fromStdString(a.name)
                                  : QStringLiteral("%1 [%2]").arg(QString::fromStdString(a.name), QString::fromStdString(a.unit));
        };
        if (axes.size() >= 2) {
            x = CanvasView::AxisWorld{map.a, map.tx, title(0)};
            y = CanvasView::AxisWorld{map.d, map.ty, title(1)};
        }
    }
    const auto describe = [](const std::optional<CanvasView::AxisWorld>& a) {
        return a ? QStringLiteral("%1,%2,%3;").arg(a->scale, 0, 'g', 17).arg(a->offset, 0, 'g', 17).arg(a->title)
                 : QStringLiteral("px;");
    };
    const std::string key = (describe(x) + describe(y)).toStdString();
    if (key == axesKey_) return;
    axesKey_ = key;
    canvas_->setAxesWorld(x, y);
}

void ImageView::describePixel(QPointF position) {
    const auto hit = frame_.hitTest(position.x(), position.y());
    if (!hit || hit->layer >= views_.size()) {
        emit pixelInfoChanged(QString());
        return;
    }
    const fv::PlaneView& view = views_[hit->layer];
    const auto x = static_cast<std::size_t>(hit->pixelX);
    const auto y = static_cast<std::size_t>(hit->pixelY);
    QString valueText;
    if (const fv::Layer& l = frame_.layers()[hit->layer]; !l.document && l.remote) {
        valueText = remoteValue(hit->layer, hit->pixelX, hit->pixelY);
    } else {
        const auto value = fv::sampleAt(view, x, y);
        valueText = value ? QString::number(*value, 'g', 7) : tr("no data");
    }
    // 0-based array indices, plus the 1-based FITS pixel convention.
    QString text = tr("x %1  y %2  (FITS %3, %4)   value %5")
                       .arg(x)
                       .arg(y)
                       .arg(x + 1)
                       .arg(y + 1)
                       .arg(valueText);
    if (const auto world = world_.toWorld(position.x(), position.y(), plane_))
        text += QStringLiteral("   ") + QString::fromStdString(fv::formatWorld(world_.axes(), *world));
    if (frame_.layers().size() > 1) {
        const fv::Layer& layer = frame_.layers()[hit->layer];
        const std::string where = layer.remote && !layer.document ? std::string() : layer.source.displayName();
        text = QStringLiteral("%1 %2   ").arg(QString::fromStdString(layer.name), QString::fromStdString(where)) + text;
    }
    emit pixelInfoChanged(text);
}

QString ImageView::remoteValue(std::size_t layer, long long x, long long y) const {
    const fv::Layer& l = frame_.layers()[layer];
    if (layer >= pyramids_.size() || !pyramids_[layer].source) return QStringLiteral("…");
    const fv::PixelRect tiled = l.remote->tiledPixels();
    if (!tiled.contains(x, y)) return tr("no data");
    const auto lx = static_cast<std::size_t>(x - tiled.x0);
    const auto ly = static_cast<std::size_t>(y - tiled.y0);
    constexpr std::size_t n = fv::TileSource::kTileSize;
    std::shared_ptr<const void> keep;
    const fv::TileSource& source = *pyramids_[layer].source;
    // Full-resolution values come with level-0 tiles (zoomed in). Until then
    // the finest level at hand gives the mean of the block the pixel is in
    // (no request per mouse move), marked as such.
    for (std::size_t level = 0; level < source.levelCount(); ++level) {
        const std::size_t px = lx >> level, py = ly >> level;
        const fv::PlaneView tile = source.readyTile({level, px / n, py / n}, keep);
        if (!tile.valid()) continue;
        const auto value = fv::sampleAt(tile, px % n, py % n);
        if (!value) return tr("no data");
        const QString number = QString::number(*value, 'g', 7);
        if (level == 0) return number;
        const int block = 1 << level;
        return tr("≈%1 (mean of %2×%2 pixels; zoom in for the pixel's own)").arg(number).arg(block);
    }
    return tr("… (zoom in for values)");
}

} // namespace fv::ui
